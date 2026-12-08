#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/core/session_random.hpp"
#include "noveltea/core/spatial_region_coverage.hpp"
#include "noveltea/core/feature_contract_graph.hpp"
#include "noveltea/core/stage_motion.hpp"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <iterator>
#include <limits>
#include <numeric>
#include <tuple>
#include <type_traits>

namespace noveltea::core {
namespace {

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

bool valid_rectangle(Rect rect)
{
    return std::isfinite(rect.x) && std::isfinite(rect.y) && std::isfinite(rect.width) &&
           std::isfinite(rect.height) && rect.width > 0 && rect.height > 0;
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

bool outside_canvas(const std::array<Vec2, 4>& corners, Rect viewport)
{
    const auto all = [&](auto predicate) { return std::ranges::all_of(corners, predicate); };
    return all([&](Vec2 p) { return p.x < viewport.x; }) ||
           all([&](Vec2 p) { return p.x > viewport.x + viewport.width; }) ||
           all([&](Vec2 p) { return p.y < viewport.y; }) ||
           all([&](Vec2 p) { return p.y > viewport.y + viewport.height; });
}

bool outside_world(Rect shape, const Mat4& world, const CameraMatrices& camera)
{
    const auto clip = multiply(camera.projection, multiply(camera.view, world));
    // Test all four corners against each canonical homogeneous clip plane.
    // Do not divide by W: a quad crossing the near plane must remain visible.
    std::array<bool, 6> outside{true, true, true, true, true, true};
    for (float x : {shape.x, shape.x + shape.width})
        for (float y : {shape.y, shape.y + shape.height}) {
            const float w = clip[3] * x + clip[7] * y + clip[15];
            for (std::size_t axis = 0; axis < 3; ++axis) {
                const float p = clip[axis] * x + clip[axis + 4] * y + clip[axis + 12];
                outside[2 * axis] &= p < -w;
                outside[2 * axis + 1] &= p > w;
            }
        }
    return std::ranges::any_of(outside, [](bool value) { return value; });
}

bool valid_source_uv(Rect uv)
{
    return valid_rectangle(uv) && uv.x >= 0 && uv.y >= 0 && uv.x + uv.width <= 1.000001f &&
           uv.y + uv.height <= 1.000001f;
}

Vec2 remap_uv(Rect uv, Vec2 point)
{
    return {uv.x + uv.width * point.x, uv.y + uv.height * point.y};
}

double orientation(Vec2 a, Vec2 b, Vec2 p)
{
    return (static_cast<double>(b.x) - a.x) * (static_cast<double>(p.y) - a.y) -
           (static_cast<double>(b.y) - a.y) * (static_cast<double>(p.x) - a.x);
}

bool on_segment(Vec2 a, Vec2 b, Vec2 p)
{
    return orientation(a, b, p) == 0 && p.x >= std::min(a.x, b.x) && p.x <= std::max(a.x, b.x) &&
           p.y >= std::min(a.y, b.y) && p.y <= std::max(a.y, b.y);
}

bool segments_intersect(Vec2 a, Vec2 b, Vec2 c, Vec2 d)
{
    const auto ab_c = orientation(a, b, c), ab_d = orientation(a, b, d);
    const auto cd_a = orientation(c, d, a), cd_b = orientation(c, d, b);
    return (((ab_c < 0 && ab_d > 0) || (ab_c > 0 && ab_d < 0)) &&
            ((cd_a < 0 && cd_b > 0) || (cd_a > 0 && cd_b < 0))) ||
           on_segment(a, b, c) || on_segment(a, b, d) || on_segment(c, d, a) || on_segment(c, d, b);
}

bool valid_polygon(std::span<const Vec2> vertices)
{
    if (vertices.empty())
        return true;
    if (vertices.size() < 3 || vertices.size() > max_input_region_polygon_vertices)
        return false;
    double area = 0;
    for (std::size_t i = 0; i < vertices.size(); ++i) {
        const auto a = vertices[i], b = vertices[(i + 1) % vertices.size()];
        const auto c = vertices[(i + 2) % vertices.size()];
        if (!(a.x >= 0 && a.x <= 1 && a.y >= 0 && a.y <= 1) || a == b || on_segment(a, b, c) ||
            on_segment(b, c, a))
            return false;
        area += orientation({}, a, b);
        for (std::size_t j = i + 2; j < vertices.size(); ++j) {
            if (i == 0 && j == vertices.size() - 1)
                continue;
            if (segments_intersect(a, b, vertices[j], vertices[(j + 1) % vertices.size()]))
                return false;
        }
    }
    return area != 0;
}

bool polygon_contains(std::span<const Vec2> vertices, Vec2 uv)
{
    if (vertices.empty())
        return true;
    bool inside = false;
    for (std::size_t i = 0, j = vertices.size() - 1; i < vertices.size(); j = i++) {
        const auto a = vertices[j], b = vertices[i];
        if (on_segment(a, b, uv))
            return true;
        if ((a.y > uv.y) != (b.y > uv.y) &&
            uv.x < a.x + (static_cast<double>(b.x) - a.x) * (uv.y - a.y) / (b.y - a.y))
            inside = !inside;
    }
    return inside;
}

bool invertible_canvas_projection(const Mat4& world)
{
    const float determinant = world[0] * world[5] - world[1] * world[4];
    const float scale = std::hypot(world[0], world[1]) * std::hypot(world[4], world[5]);
    return std::isfinite(determinant) && std::isfinite(scale) && scale > 0 &&
           std::abs(determinant) > 1e-6f * scale;
}

std::int32_t cross_owner_priority(const InputRegion& region)
{
    return region.legacy_owner_order ? 0 : region.input_order;
}

bool region_order(const InputRegion& a, const InputRegion& b)
{
    if (a.input_order != b.input_order)
        return a.input_order > b.input_order;
    if (a.legacy_owner_order != b.legacy_owner_order)
        return a.legacy_owner_order;
    return a.legacy_owner_order && a.id < b.id;
}

bool valid_region(const InputRegion& region)
{
    const auto finite = [](Vec3 v) {
        return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
    };
    if ((region.mask_mode != InputMaskMode::Alpha &&
         region.mask_mode != InputMaskMode::AlphaOrLuminance &&
         region.mask_mode != InputMaskMode::Indexed) ||
        // V1 visual-alpha lowering also retains its source Image reference.
        // The additive highlighted contract must identify only one mask.
        (region.has_highlight() && region.alpha_mask && region.sample_visual_alpha) ||
        (region.uses_explicit_mask_coverage() &&
         (!region.alpha_mask || region.sample_visual_alpha)) ||
        (region.mask_mode == InputMaskMode::Indexed
             ? (!region.mask_index || *region.mask_index == 0)
             : region.mask_index.has_value()) ||
        !(region.alpha_threshold >= 0 && region.alpha_threshold <= 1) ||
        !valid_source_uv(region.source_uv) || !valid_source_uv(region.polygon_uv) ||
        !(region.hit_tolerance_px >= 0 &&
          region.hit_tolerance_px <= max_input_region_hit_tolerance_px))
        return false;
    if (const auto* rect = std::get_if<Rect>(&region.shape))
        return valid_rectangle(*rect) && valid_polygon(region.polygon);
    const auto& box = std::get<InputBox>(region.shape);
    return region.polygon.empty() && region.hit_tolerance_px == 0 && !region.alpha_mask &&
           !region.sample_visual_alpha && finite(box.minimum) && finite(box.maximum) &&
           box.minimum.x < box.maximum.x && box.minimum.y < box.maximum.y &&
           box.minimum.z < box.maximum.z;
}

bool alpha_admits(const InputRegion& region, std::optional<float> alpha)
{
    return region.admits_input &&
           ((!region.alpha_mask && !region.sample_visual_alpha) ||
            (alpha && std::isfinite(*alpha) && *alpha >= region.alpha_threshold && *alpha <= 1));
}

struct ExpandedNode {
    StageNodeAddress address;
    AuthoredStageNodeId authored;
    std::optional<std::size_t> parent_index;
    const StageNode* definition;
    std::optional<StageNode> bound = std::nullopt;
    CompositionInputs mount_inputs = {};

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

Result<void, Diagnostics> apply_composition_bindings(StageNode& node,
                                                     const CompositionContract* contract,
                                                     const CompositionInputs& inputs,
                                                     const CompositionContract* nested,
                                                     const std::string& path)
{
    using K = CompositionInputKind;
    for (const auto& [target, name] : node.bindings) {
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
        const auto& type = declared->second.type;
        const auto& value = effective->second;
        if (target == "visible" && type.kind == K::Boolean) {
            node.visible = std::get<bool>(value);
        } else if (target.starts_with("motion.")) {
            if (!node.motion)
                node.motion.emplace();
            if (target == "motion.track" && type.kind == K::MotionTrack)
                node.motion->track = std::get<MotionTrackId>(value);
            else if (target == "motion.enabled" && type.kind == K::Boolean)
                node.motion->enabled = std::get<bool>(value);
            else if (target == "motion.playbackRate" &&
                     (type.kind == K::Integer || type.kind == K::Number))
                node.motion->playback_rate =
                    std::holds_alternative<double>(value)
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
            node.inputs.emplace(child, value);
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
                for (auto& attachment : node.attachments)
                    if (auto* visual = std::get_if<Visual>(&attachment); visual && visual->material)
                        application = &*visual->material;
            const auto field = std::string_view(target).substr(flatten ? 27 : 20);
            if (!application || !bind_material(*application, field, type, value))
                return reject("Invalid local Material Application binding");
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

class StageExpansion {
public:
    StageExpansion(const SpatialDefinitions& definitions, std::optional<StageSpace> space,
                   const CompositionAssetKinds* assets = nullptr,
                   const StageMountKey* mount = nullptr,
                   const CompositionDesiredInputs* desired = nullptr)
        : m_definitions(definitions), m_space(space), m_assets(assets), m_mount(mount),
          m_desired(desired)
    {
    }

    Result<std::vector<ExpandedNode>, Diagnostics> expand(const Stage& stage)
    {
        if (!visit(stage.nodes, stage.id, {}, {}, std::nullopt, 0, nullptr, {},
                   record_path(m_definitions.stages, stage.id, "stages") + "/nodes"))
            return Result<std::vector<ExpandedNode>, Diagnostics>::failure(std::move(m_errors));
        if (!validate_text_motion_targets())
            return Result<std::vector<ExpandedNode>, Diagnostics>::failure(std::move(m_errors));
        std::set<StageNodeAddress> cameras;
        for (const auto& node : m_nodes)
            if (std::any_of(node.effective().attachments.begin(),
                            node.effective().attachments.end(),
                            [](const auto& a) { return std::holds_alternative<Camera>(a); }))
                cameras.insert(node.address);
        std::set<RenderSurfaceId> surfaces;
        for (const auto& output : stage.outputs) {
            if (!cameras.contains(output.camera))
                return fail<std::vector<ExpandedNode>>(
                    "spatial.missing_camera",
                    "Stage output does not reference a Camera: " + address_text(output.camera));
            if (const auto* viewport = std::get_if<ViewportOutput>(&output.target)) {
                if (!valid_output(*viewport))
                    return fail<std::vector<ExpandedNode>>("spatial.invalid_viewport",
                                                           "Invalid normalized Stage viewport");
            } else if (!surfaces.insert(std::get<RenderSurfaceId>(output.target)).second) {
                return fail<std::vector<ExpandedNode>>(
                    "spatial.duplicate_surface_producer",
                    "Multiple Camera outputs produce one Render Surface");
            }
        }
        return Result<std::vector<ExpandedNode>, Diagnostics>::success(std::move(m_nodes));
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
                for (const auto& [target, name] : node.bindings) {
                    (void)target;
                    ++handle_bindings[name];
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
        if (!visit(composition.nodes, composition.id, {}, {}, std::nullopt, 0,
                   &composition.contract, inputs.value(), path + "/nodes"))
            return Result<void, Diagnostics>::failure(std::move(m_errors));
        if (!validate_text_motion_targets())
            return Result<void, Diagnostics>::failure(std::move(m_errors));
        return Result<void, Diagnostics>::success();
    }

private:
    bool validate_text_motion_targets()
    {
        // Record track paths are relative to the binding occurrence, including
        // descendants introduced by Composition expansion. Resolve them using
        // the same parent-before-child order as the runtime sampler.
        std::optional<std::map<std::pair<std::size_t, StageNodeId>, std::size_t>> children;
        std::map<const MotionTrack*, std::set<MotionChannel>> channels_by_track;
        for (std::size_t i = 0; i < m_nodes.size(); ++i) {
            const auto& effective = m_nodes[i].effective();
            const MotionTrack* track = nullptr;
            if (effective.motion && effective.motion->track) {
                if (const auto found = m_definitions.motion_tracks.find(*effective.motion->track);
                    found != m_definitions.motion_tracks.end())
                    track = &found->second;
            } else if (effective.ambient_motion) {
                track = &*effective.ambient_motion;
            }
            if (!track)
                continue;
            auto found = channels_by_track.find(track);
            if (found == channels_by_track.end()) {
                auto channels = motion_track_channels(*track);
                if (!channels) {
                    m_errors = std::move(channels).error();
                    return false;
                }
                found = channels_by_track.emplace(track, std::move(channels).value()).first;
            }
            for (const auto& channel : found->second) {
                if (channel.property != MotionProperty::TextReveal)
                    continue;
                std::size_t target = i;
                if (!channel.target.empty() && !children) {
                    children.emplace();
                    for (std::size_t j = 0; j < m_nodes.size(); ++j)
                        if (m_nodes[j].parent_index)
                            children->emplace(
                                std::pair{*m_nodes[j].parent_index, m_nodes[j].definition->id}, j);
                }
                for (const auto& segment : channel.target) {
                    const auto child = children->find({target, segment});
                    if (child == children->end())
                        return error("motion.text_reveal_target", "textReveal target is missing");
                    target = child->second;
                }
                if (std::ranges::none_of(
                        m_nodes[target].effective().attachments,
                        [](const auto& a) { return std::holds_alternative<StageText>(a); }))
                    return error("motion.text_reveal_target",
                                 "textReveal requires a Stage Text attachment");
            }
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
               const std::string& nodes_path)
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
            if (m_nodes.size() >= max_expanded_stage_nodes)
                return error("spatial.node_limit", "Expanded Stage exceeds its node limit");
            const auto nested = node.composition
                                    ? m_definitions.compositions.find(*node.composition)
                                    : m_definitions.compositions.end();
            const auto* nested_contract =
                nested == m_definitions.compositions.end() ? nullptr : &nested->second.contract;
            std::optional<StageNode> bound;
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
                                        node.grid_mesh,
                                        node.flatten_material,
                                        node.ambient_motion,
                                        node.inputs,
                                        node.bindings,
                                        node.motion,
                                        node.reactive_drivers});
                auto applied = apply_composition_bindings(*bound, contract, inputs, nested_contract,
                                                          node_path);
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
            if (!effective.composition && !effective.inputs.empty()) {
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
            if (effective.motion && effective.motion->track) {
                const auto track = m_definitions.motion_tracks.find(*effective.motion->track);
                if (track == m_definitions.motion_tracks.end()) {
                    m_errors.push_back(Diagnostic{.code = "motion.missing_track",
                                                  .message = "Unknown selected Motion Track",
                                                  .json_pointer = node_path + "/motion/track"});
                    return false;
                }
                for (std::size_t marker_index = 0; marker_index < track->second.markers.size();
                     ++marker_index) {
                    const auto& marker = track->second.markers[marker_index];
                    if (!marker.composition_signal)
                        continue;
                    const auto signal_path =
                        record_path(m_definitions.motion_tracks, track->first, "motionTracks") +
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
            if (node.composition) {
                if (instances.size() >= max_composition_depth)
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
                               "/nodes"))
                    return false;
                m_active_compositions.erase(*node.composition);
            }
            if (!visit(node.children, record, instances, path, index, depth + 1, contract, inputs,
                       node_path + "/children"))
                return false;
        }
        return true;
    }

    const SpatialDefinitions& m_definitions;
    std::optional<StageSpace> m_space;
    const CompositionAssetKinds* m_assets;
    const StageMountKey* m_mount;
    const CompositionDesiredInputs* m_desired;
    std::set<CompositionId> m_active_compositions;
    std::vector<ExpandedNode> m_nodes;
    Diagnostics m_errors;
};

SavedStageNodeKey project_key(const StageNodeKey& key, const SavedPresentationOwner& owner)
{
    return SavedStageNodeKey{owner, key.mount.slot, key.address};
}

} // namespace

std::optional<std::vector<std::array<Vec2, 3>>>
input_region_highlight_triangles(const InputRegion& region)
{
    if (!std::holds_alternative<Rect>(region.shape) || !valid_polygon(region.polygon) ||
        !valid_source_uv(region.polygon_uv))
        return std::nullopt;
    std::vector<Vec2> vertices = region.polygon;
    if (vertices.empty())
        vertices = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    double area = 0;
    for (std::size_t i = 0; i < vertices.size(); ++i)
        area += orientation({}, vertices[i], vertices[(i + 1) % vertices.size()]);
    const double winding = area > 0 ? 1 : -1;
    const auto crop = region.polygon_uv;
    std::vector<std::array<Vec2, 3>> result;
    const auto append = [&](Vec2 a, Vec2 b, Vec2 c) {
        // Clip each convex triangle independently; disconnected intersections
        // of a concave authored polygon cannot introduce a bridging edge.
        std::vector<Vec2> clipped{a, b, c};
        for (int edge = 0; edge < 4 && !clipped.empty(); ++edge) {
            const auto distance = [&](Vec2 p) -> double {
                switch (edge) {
                case 0:
                    return double{p.x} - crop.x;
                case 1:
                    return double{crop.x} + crop.width - p.x;
                case 2:
                    return double{p.y} - crop.y;
                default:
                    return double{crop.y} + crop.height - p.y;
                }
            };
            std::vector<Vec2> next;
            for (std::size_t i = 0; i < clipped.size(); ++i) {
                const auto from = clipped[i], to = clipped[(i + 1) % clipped.size()];
                const auto d0 = distance(from), d1 = distance(to);
                if (d0 >= 0)
                    next.push_back(from);
                if ((d0 < 0 && d1 > 0) || (d0 > 0 && d1 < 0)) {
                    const auto t = d0 / (d0 - d1);
                    next.push_back(
                        {static_cast<float>(std::lerp(double{from.x}, double{to.x}, t)),
                         static_cast<float>(std::lerp(double{from.y}, double{to.y}, t))});
                }
            }
            clipped = std::move(next);
        }
        for (auto& point : clipped)
            point = {std::clamp((point.x - crop.x) / crop.width, 0.f, 1.f),
                     std::clamp((point.y - crop.y) / crop.height, 0.f, 1.f)};
        for (std::size_t i = 2; i < clipped.size(); ++i)
            if (orientation(clipped[0], clipped[i - 1], clipped[i]) != 0)
                result.push_back({clipped[0], clipped[i - 1], clipped[i]});
    };
    while (vertices.size() > 3) {
        bool removed = false;
        for (std::size_t i = 0; i < vertices.size(); ++i) {
            const auto before = (i + vertices.size() - 1) % vertices.size();
            const auto after = (i + 1) % vertices.size();
            const auto a = vertices[before], b = vertices[i], c = vertices[after];
            const auto turn = orientation(a, b, c) * winding;
            if (turn < 0)
                continue;
            if (turn > 0) {
                bool occupied = false;
                for (std::size_t j = 0; j < vertices.size(); ++j) {
                    if (j == before || j == i || j == after)
                        continue;
                    const auto p = vertices[j];
                    if (orientation(a, b, p) * winding >= 0 &&
                        orientation(b, c, p) * winding >= 0 &&
                        orientation(c, a, p) * winding >= 0) {
                        occupied = true;
                        break;
                    }
                }
                if (occupied)
                    continue;
                append(a, b, c);
            }
            vertices.erase(vertices.begin() + i);
            removed = true;
            break;
        }
        if (!removed)
            return std::nullopt;
    }
    append(vertices[0], vertices[1], vertices[2]);
    return result;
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
                       .highlight = region.highlight};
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

std::optional<compiled::Visual> input_region_highlight_source(const StageAttachment& attachment)
{
    if (const auto* visual = std::get_if<Visual>(&attachment))
        return visual->source;
    if (const auto* mesh = std::get_if<Mesh>(&attachment);
        mesh && mesh->primitive == MeshPrimitive::Plane && mesh->texture)
        return compiled::ImageVisual{*mesh->texture};
    return std::nullopt;
}

namespace {
bool aligned_region_bounds(const InputRegion& region, Rect owner, Rect uv, bool world_plane)
{
    const auto* bounds = std::get_if<Rect>(&region.shape);
    if (!bounds)
        return false;
    // A sub-envelope may occupy any portion of the owner raster, provided
    // its local geometry and source UVs describe the same texels.
    const auto& source = region.source_uv;
    const auto near = [](float a, float b) {
        return std::abs(a - b) <= 8 * std::numeric_limits<float>::epsilon() *
                                      std::max({1.f, std::abs(a), std::abs(b)});
    };
    if (!valid_source_uv(uv) || !valid_source_uv(source) || source.x < uv.x || source.y < uv.y ||
        (!near(source.x + source.width, uv.x + uv.width) &&
         source.x + source.width > uv.x + uv.width) ||
        (!near(source.y + source.height, uv.y + uv.height) &&
         source.y + source.height > uv.y + uv.height))
        return false;
    const float x = (source.x - uv.x) / uv.width;
    const float y = (source.y - uv.y) / uv.height;
    const float width = source.width / uv.width;
    const float height = source.height / uv.height;
    return near(bounds->x, owner.x + x * owner.width) &&
           near(bounds->y, owner.y + (world_plane ? 1 - y - height : y) * owner.height) &&
           near(bounds->width, width * owner.width) && near(bounds->height, height * owner.height);
}
} // namespace

std::optional<std::size_t>
input_region_highlight_owner(const InputRegion& region,
                             std::span<const StageAttachment> attachments)
{
    std::optional<std::size_t> result;
    std::size_t raster_owners = 0;
    for (std::size_t i = 0; i < attachments.size(); ++i) {
        if (input_region_highlight_source(attachments[i]) ||
            (std::holds_alternative<Mesh>(attachments[i]) &&
             std::get<Mesh>(attachments[i]).primitive == MeshPrimitive::Box &&
             std::get<Mesh>(attachments[i]).texture))
            ++raster_owners;
        bool aligned = false;
        if (const auto* visual = std::get_if<Visual>(&attachments[i]))
            aligned = visual->source &&
                      (aligned_region_bounds(region, visual->bounds, visual->source_uv, false) ||
                       aligned_region_bounds(region, visual->bounds, visual->source_uv, true)) &&
                      visual->tracks.empty() && visual->scroll_per_second == Vec2{};
        else if (const auto* mesh = std::get_if<Mesh>(&attachments[i]))
            aligned =
                mesh->primitive == MeshPrimitive::Plane && mesh->texture &&
                aligned_region_bounds(
                    region, Rect{-mesh->size.x / 2, -mesh->size.y / 2, mesh->size.x, mesh->size.y},
                    {0, 0, 1, 1}, true);
        if (!aligned)
            continue;
        if (result)
            return std::nullopt;
        result = i;
    }
    return region.sample_visual_alpha && raster_owners != 1 ? std::nullopt : result;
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
                   (!depth->zpos || (std::isfinite((*depth->zpos)[0]) &&
                                    std::isfinite((*depth->zpos)[1]) &&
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
        return !slot.anchor.terminal.empty() && std::isfinite(slot.radius) &&
               slot.radius >= 0 && seen.insert(slot.anchor).second;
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
        const auto x = static_cast<std::size_t>(
            std::min<double>(mask.width - 1, double{uv.x} * mask.width));
        const auto y = static_cast<std::size_t>(
            std::min<double>(mask.height - 1, double{uv.y} * mask.height));
        return mask.texels[y * mask.width + x];
    };
    const auto unit_uv = [](Vec2 uv) {
        return uv.x >= 0 && uv.x <= 1 && uv.y >= 0 && uv.y <= 1;
    };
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
                 region.bounds.y + region.bounds.height *
                                       (canvas_region ? point->y : 1 - point->y),
                 0};
        if (depth) {
            const auto& policy = *canvas_region->depth;
            const auto luma = texel(*depth, *point) / 255.0;
            placement.scale = static_cast<float>(
                std::lerp(double{policy.min_scale}, double{policy.max_scale}, luma));
            if (policy.painter_order)
                placement.painter_order = static_cast<std::int32_t>(std::round(
                    std::lerp(static_cast<double>((*policy.painter_order)[0]),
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

Result<void, Diagnostics> validate_stage_node(const StageNode& node,
                                              std::optional<StageSpace> space)
{
    if (node.motion && (!node.motion->track || !std::isfinite(node.motion->playback_rate) ||
                        node.motion->playback_rate <= 0 || node.motion->playback_rate > 64))
        return fail<void>("composition.invalid_motion", "Invalid Stage Node Motion Track binding");
    if (!local_matrix(node.transform))
        return fail<void>("spatial.invalid_transform",
                          "Invalid Stage Node transform: " + node.id.text());
    if (node.reactive_drivers.size() > 64 ||
        !std::ranges::all_of(node.reactive_drivers, valid_reactive_driver))
        return fail<void>("spatial.invalid_reactive_driver", "Invalid Reactive Driver list");
    if (node.canvas_bounds && !valid_rectangle(*node.canvas_bounds))
        return fail<void>("spatial.invalid_canvas_bounds", "Invalid Stage Node canvas bounds");
    const bool canvas = space == StageSpace::Canvas2D;
    if ((node.flatten && space == StageSpace::World3D) ||
        (!node.flatten && (node.grid_mesh || node.flatten_material)))
        return fail<void>("spatial.invalid_flatten", "Flatten is a Canvas-only group operation");
    // Keep every grid vertex addressable with the 16-bit Engine2D index path.
    if (node.grid_mesh &&
        (!node.grid_mesh->columns || !node.grid_mesh->rows ||
         (std::uint64_t{node.grid_mesh->columns} + 1) * (std::uint64_t{node.grid_mesh->rows} + 1) >
             65536))
        return fail<void>("spatial.invalid_grid_mesh", "Invalid flatten grid subdivisions");
    if (!std::isfinite(node.canvas.zpos) || node.canvas.plane > PresentationPlane::WorldOverlay ||
        (canvas && node.transform.billboard != Billboard::None))
        return fail<void>("spatial.invalid_canvas_node", "Invalid Canvas placement or billboard");
    bool camera_seen = false;
    const Mesh* panel_mesh = nullptr;
    std::size_t mesh_count = 0;
    std::size_t layout_count = 0;
    bool text_seen = false;
    bool drop_surface_seen = false;
    bool rectangular_regions = true;
    std::set<InputRegionId> regions;
    std::set<std::pair<AssetId, std::uint8_t>> indexed_regions;
    for (const auto& attachment : node.attachments) {
        if (const auto* camera = std::get_if<Camera>(&attachment)) {
            if (camera_seen || !valid_projection(camera->projection) ||
                node.transform.billboard != Billboard::None ||
                (space && canvas != std::holds_alternative<Canvas2D>(camera->projection)))
                return fail<void>("spatial.invalid_camera",
                                  "Duplicate, invalid, or cross-space Camera");
            camera_seen = true;
        } else if (const auto* region = std::get_if<InputRegion>(&attachment)) {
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
        } else if (const auto* visual = std::get_if<Visual>(&attachment)) {
            if (space == StageSpace::World3D && visual->material)
                return fail<void>("spatial.world_material_unavailable",
                                  "World Visual requires the built-in Material");
            if ((!visual->source && !visual->material && !visual->color) ||
                !valid_rectangle(visual->bounds) || !valid_source_uv(visual->source_uv))
                return fail<void>("spatial.invalid_visual",
                                  "Visual needs a source, color, or Material and valid bounds");
        } else if (const auto* mesh = std::get_if<Mesh>(&attachment)) {
            panel_mesh = mesh;
            ++mesh_count;
            if (mesh->material)
                return fail<void>("spatial.world_material_unavailable",
                                  "Mesh requires the built-in Material");
            if (canvas)
                return fail<void>("spatial.cross_space_mesh", "Mesh requires a 3D World Stage");
            if (!std::isfinite(mesh->size.x) || !std::isfinite(mesh->size.y) ||
                !std::isfinite(mesh->size.z) || mesh->size.x <= 0 || mesh->size.y <= 0 ||
                mesh->size.z <= 0)
                return fail<void>("spatial.invalid_mesh_size",
                                  "Mesh size must be finite and positive");
        } else if (const auto* text = std::get_if<StageText>(&attachment)) {
            if (text_seen || !valid_rectangle(text->bounds) ||
                std::holds_alternative<LuaTextExpression>(text->content.source) ||
                !std::isfinite(text->reveal) || text->reveal < 0 || text->reveal > 1 ||
                !std::isfinite(text->reveal_feather_glyphs) || text->reveal_feather_glyphs <= 0 ||
                !std::isfinite(text->pixels_per_meter) || text->pixels_per_meter <= 0 ||
                text->alignment > StageTextAlignment::End || text->wrap > StageTextWrap::Character)
                return fail<void>("spatial.invalid_text", "Duplicate or invalid Stage Text");
            text_seen = true;
        } else if (const auto* surface = std::get_if<DropSurface>(&attachment)) {
            if (drop_surface_seen || !valid_drop_surface(*surface, space) ||
                node.transform.billboard != Billboard::None)
                return fail<void>("spatial.invalid_drop_surface",
                                  "Duplicate, invalid, or cross-space Drop Surface");
            drop_surface_seen = true;
        } else if (std::holds_alternative<LayoutSurface>(attachment)) {
            ++layout_count;
        }
    }
    if (layout_count && (canvas || layout_count != 1 || mesh_count != 1 ||
                         panel_mesh->primitive != MeshPrimitive::Plane || regions.size() > 1 ||
                         !rectangular_regions))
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

Result<void, Diagnostics> validate_stage_definition(const SpatialDefinitions& definitions,
                                                    const Stage& stage)
{
    auto expanded = StageExpansion(definitions, stage.space).expand(stage);
    return expanded ? Result<void, Diagnostics>::success()
                    : Result<void, Diagnostics>::failure(std::move(expanded.error()));
}

Result<void, Diagnostics> validate_composition_definition(const SpatialDefinitions& definitions,
                                                          const Composition& composition,
                                                          const CompositionAssetKinds* assets,
                                                          const CompositionInputs& overrides)
{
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

std::optional<SpatialHitResult> pick_input_region(StageOccurrenceId node, const InputRegion& region,
                                                  const SpatialRay& ray, const Mat4& world,
                                                  std::optional<float> sampled_alpha)
{
    if (!valid_region(region) || !alpha_admits(region, sampled_alpha))
        return std::nullopt;
    const auto hit = std::visit(
        [&](const auto& shape) {
            using T = std::decay_t<decltype(shape)>;
            if constexpr (std::is_same_v<T, Rect>)
                return intersect_rectangle(ray, world, shape);
            else
                return intersect_box(ray, world, shape.minimum, shape.maximum);
        },
        region.shape);
    if (!hit)
        return std::nullopt;
    if (hit->uv &&
        ((!region.include_max_x && hit->uv->x >= 1) || (!region.include_max_y && hit->uv->y >= 1) ||
         !polygon_contains(region.polygon, remap_uv(region.polygon_uv, *hit->uv))))
        return std::nullopt;
    return SpatialHitResult{node,
                            region.id,
                            hit->local_position,
                            hit->world_position,
                            hit->distance,
                            hit->uv ? std::optional{remap_uv(region.source_uv, *hit->uv)}
                                    : std::nullopt,
                            hit->normal};
}

std::optional<SpatialHitResult> pick_canvas_region(StageOccurrenceId node,
                                                   const InputRegion& region, Vec2 stage_point,
                                                   const Mat4& world,
                                                   std::optional<float> sampled_alpha)
{
    const auto* rect = std::get_if<Rect>(&region.shape);
    const auto inverse = inverse_affine(world);
    if (!rect || !inverse || !valid_region(region) || !alpha_admits(region, sampled_alpha))
        return std::nullopt;
    // Solve the orthographic XY projection of the local rectangle, not a fictitious 3D distance.
    const float determinant = world[0] * world[5] - world[1] * world[4];
    if (!invertible_canvas_projection(world))
        return std::nullopt;
    const float x = stage_point.x - world[12], y = stage_point.y - world[13];
    const Vec3 local{(x * world[5] - y * world[4]) / determinant,
                     (world[0] * y - world[1] * x) / determinant, 0};
    if (!rect->contains({local.x, local.y}) ||
        (!region.include_max_x && local.x >= rect->x + rect->width) ||
        (!region.include_max_y && local.y >= rect->y + rect->height))
        return std::nullopt;
    const Vec2 uv{(local.x - rect->x) / rect->width, (local.y - rect->y) / rect->height};
    if (!polygon_contains(region.polygon, remap_uv(region.polygon_uv, uv)))
        return std::nullopt;
    return SpatialHitResult{node,         region.id,
                            local,        transform_point(world, local),
                            std::nullopt, remap_uv(region.source_uv, uv),
                            std::nullopt};
}

std::optional<SpatialHitResult> pick_world_hit(const std::vector<SpatialPickCandidate>& candidates)
{
    float occlusion = std::numeric_limits<float>::infinity();
    for (const auto& candidate : candidates) {
        if (!std::isfinite(candidate.distance) || candidate.distance < 0)
            continue;
        if (candidate.opaque_occluder)
            occlusion = std::min(occlusion, candidate.distance);
    }
    const SpatialPickCandidate* nearest = nullptr;
    for (const auto& candidate : candidates) {
        if (!candidate.hit || !std::isfinite(candidate.distance) || candidate.distance < 0 ||
            candidate.distance > occlusion)
            continue;
        if (!nearest || candidate.input_order > nearest->input_order ||
            (candidate.input_order == nearest->input_order &&
             candidate.distance < nearest->distance))
            nearest = &candidate;
    }
    return nearest ? nearest->hit : std::nullopt;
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

const StageNode* find_composition_mount(const SpatialDefinitions& spatial, const RoomId& room,
                                        const StageMountSlotId& slot,
                                        const StageNodeAddress& address)
{
    if (!valid_stage_node_address(address))
        return nullptr;
    const auto room_mounts = spatial.room_mounts.find(room);
    if (room_mounts == spatial.room_mounts.end())
        return nullptr;
    const auto mount = std::ranges::find(room_mounts->second, slot, &RoomStageMount::slot);
    if (mount == room_mounts->second.end())
        return nullptr;
    const auto stage = spatial.stages.find(mount->stage);
    if (stage == spatial.stages.end())
        return nullptr;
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
    for (const auto& path : address.composition_instances) {
        const auto* instance = find_path(*nodes, path);
        if (!instance || !instance->composition)
            return nullptr;
        const auto composition = spatial.compositions.find(*instance->composition);
        if (composition == spatial.compositions.end())
            return nullptr;
        nodes = &composition->second.nodes;
    }
    const auto* target = find_path(*nodes, address.terminal);
    return target && target->composition ? target : nullptr;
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
    return find_path(*nodes, key.address.terminal) != nullptr;
}

const StageNode* find_public_composition_mount(const SpatialDefinitions& spatial,
                                               const RoomId& room, const StageMountSlotId& slot,
                                               const StageNodeAddress& address)
{
    return address.composition_instances.empty()
               ? find_composition_mount(spatial, room, slot, address)
               : nullptr;
}

Result<void, Diagnostics> validate_composition_mount_inputs(const CompiledProject& project,
                                                            const RoomId& room,
                                                            const StageMountSlotId& slot,
                                                            const StageNodeAddress& address,
                                                            const CompositionInputs& overrides)
{
    const auto invalid_target = [] {
        return fail<void>("composition.invalid_desired_target",
                          "Desired inputs require a public Stage Composition mount");
    };
    const auto* spatial = project.spatial();
    const auto* target =
        spatial ? find_public_composition_mount(*spatial, room, slot, address) : nullptr;
    if (!target)
        return invalid_target();
    const auto composition = spatial->compositions.find(*target->composition);
    if (composition == spatial->compositions.end())
        return invalid_target();
    CompositionAssetKinds kinds;
    for (const auto& asset : project.assets())
        kinds.emplace(asset.id, asset.kind);
    auto resolved = resolve_composition_inputs(composition->second.contract, target->inputs,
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

Result<StageOccurrences, Diagnostics>
StageOccurrences::prepare(const SpatialDefinitions& definitions,
                          const std::vector<StageMount>& mounts,
                          const std::map<StageMountKey, Stage>& resolved) const
{
    return prepare_with_composition_inputs(definitions, mounts, resolved, {});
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
        auto expanded = StageExpansion(definitions, stage.space, nullptr, &mount.key,
                                       desired.empty() ? nullptr : &desired)
                            .expand(stage);
        if (!expanded)
            return Result<StageOccurrences, Diagnostics>::failure(std::move(expanded.error()));
        MountedStage mounted{mount.key,           stage.id, stage.space, {}, stage.outputs,
                             stage.motion_tracks, {},       mount.reset};
        const auto prior = std::ranges::find(m_snapshot.stages, mount.key, &MountedStage::key);
        const bool retain_mount = prior != m_snapshot.stages.end() && prior->reset == mount.reset;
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
            mounted.nodes.push_back(
                {key, entry.authored, *occurrence, parent, node.transform, node.canvas,
                 node.attachments, node.visible, node.canvas_bounds, node.flatten, node.grid_mesh,
                 node.flatten_material, node.ambient_motion, node.composition, entry.mount_inputs,
                 node.motion, node.reactive_drivers, node.authoring_layout_placeholder});
            mounted.nodes.back().room_authoring_target = node.room_authoring_target;
            mounted.nodes.back().room_authoring_placement = node.room_authoring_placement;
            if (const auto* id = std::get_if<CompositionId>(&entry.authored.record)) {
                const auto composition = definitions.compositions.find(*id);
                if (composition == definitions.compositions.end())
                    return fail<StageOccurrences>("spatial.missing_composition",
                                                  "Unknown Composition: " + id->text());
                const auto& contract = composition->second.contract;
                for (const auto& [target, name] : entry.definition->bindings) {
                    if (!target.starts_with("transform."))
                        continue;
                    const auto input = contract.inputs.find(name);
                    if (input == contract.inputs.end())
                        continue;
                    mounted.nodes.back().transform_bindings.emplace(
                        target, CompositionTransformBinding{name, input->second.type.kind,
                                                            input->second.viewport_handle});
                }
            }
        }
        for (const auto& output : stage.outputs) {
            const auto camera = keys.find(StageNodeKey{mount.key, output.camera});
            if (camera == keys.end())
                return fail<StageOccurrences>("spatial.missing_camera",
                                              "Stage output has no mounted Camera");
            next.outputs.push_back({mount.key, camera->second, output.target});
        }
        next.stages.push_back(std::move(mounted));
    }
    next.motion_tracks = definitions.motion_tracks;
    for (const auto& [key, inputs] : desired) {
        (void)inputs;
        if (!keys.contains(key))
            return fail<StageOccurrences>(
                "composition.invalid_desired_target",
                "Desired Composition inputs reference an unmounted Stage Node");
    }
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
        if (value.position)
            target.position = value.position;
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
    }
    m_snapshot.desired = std::move(mounted);
    return Result<std::vector<StageNodeKey>, Diagnostics>::success(std::move(missing));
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
            effective.insert_or_assign(alias->second, value);
        }
    }
    for (const auto& [key, value] : effective) {
        const auto* node = resolve(key);
        if (!node) {
            if (owners.contains(key.mount.owner))
                missing.push_back(key);
            continue;
        }
        if (!valid_stage_node_motion(value))
            return fail<std::vector<StageNodeKey>>("spatial.invalid_desired_motion",
                                                   "Invalid Stage Node motion override");
        if (const auto* bound = std::get_if<BoundStageNodeMotion>(&value)) {
            if (bound->track.kind == MotionTrackRefKind::Record) {
                if (!m_snapshot.motion_tracks.contains(bound->track.id))
                    return fail<std::vector<StageNodeKey>>("motion.missing_track",
                                                           "Unknown standalone Motion Track: " +
                                                               bound->track.id.text());
            } else {
                const auto stage = std::ranges::find_if(
                    m_snapshot.stages, [&](const auto& s) { return s.key == key.mount; });
                bool found_inline = false;
                if (stage != m_snapshot.stages.end()) {
                    if (const auto* comp_id = std::get_if<CompositionId>(&node->authored.record)) {
                        if (const auto it = stage->composition_motion_tracks.find(*comp_id);
                            it != stage->composition_motion_tracks.end()) {
                            found_inline = std::ranges::any_of(
                                it->second, [&](const auto& t) { return t.id == bound->track.id; });
                        }
                    } else {
                        found_inline =
                            std::ranges::any_of(stage->motion_tracks, [&](const auto& t) {
                                return t.id == bound->track.id;
                            });
                    }
                }
                if (!found_inline)
                    return fail<std::vector<StageNodeKey>>("motion.missing_track",
                                                           "Unknown inline Motion Track: " +
                                                               bound->track.id.text());
            }
        }
        mounted.emplace(key, value);
    }
    m_snapshot.desired_motion = std::move(mounted);
    return Result<std::vector<StageNodeKey>, Diagnostics>::success(std::move(missing));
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

Result<std::vector<EvaluatedStageNode>, Diagnostics> evaluate_stage(
    const MountedStage& stage, const StageDesiredState& desired,
    const StageTransformSamples& motion_replace, const StageTransformSamples& finite_operations,
    const StageTransformSamples& motion_additive, const StageTransformSamples& disposable)
{
    std::map<StageOccurrenceId, Mat4> world;
    std::vector<EvaluatedStageNode> evaluated;
    const TransformOverride empty;
    for (const auto& node : stage.nodes) {
        const auto d = desired.find(node.key);
        const auto f = finite_operations.find(node.occurrence);
        const auto t = disposable.find(node.occurrence);
        const auto r = motion_replace.find(node.occurrence);
        const auto a = motion_additive.find(node.occurrence);
        const Mat4* parent = &identity_matrix;
        if (node.parent) {
            const auto p = world.find(*node.parent);
            if (p == world.end())
                return fail<std::vector<EvaluatedStageNode>>("spatial.missing_parent",
                                                             "Missing evaluated parent");
            parent = &p->second;
        }
        auto transform =
            evaluate_transform(node.authored_transform, d == desired.end() ? empty : d->second,
                               r == motion_replace.end() ? empty : r->second,
                               f == finite_operations.end() ? empty : f->second,
                               a == motion_additive.end() ? empty : a->second,
                               t == disposable.end() ? empty : t->second, *parent);
        if (!transform)
            return fail<std::vector<EvaluatedStageNode>>("spatial.invalid_transform",
                                                         "Invalid evaluated Stage Node transform");
        world.emplace(node.occurrence, transform->world);
        evaluated.push_back({node.occurrence, *transform});
    }
    return Result<std::vector<EvaluatedStageNode>, Diagnostics>::success(std::move(evaluated));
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
                       const StageViewOverride* workspace_view)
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
    }
    CanvasStageOutputFrame frame{stage.key, output.camera, target_viewport, admits_input, {}, {}};
    if (!visible)
        return Result<CanvasStageOutputFrame, Diagnostics>::success(std::move(frame));

    auto evaluated = evaluate_stage(stage, desired, samples.motion_replace, samples.finite,
                                    samples.motion_additive, samples.disposable);
    if (!evaluated)
        return Result<CanvasStageOutputFrame, Diagnostics>::failure(std::move(evaluated).error());
    const auto camera = std::ranges::find_if(
        stage.nodes, [&](const auto& node) { return node.occurrence == output.camera; });
    if (camera == stage.nodes.end())
        return fail<CanvasStageOutputFrame>("spatial.missing_camera", "Missing mounted Camera");
    const Canvas2D* projection = nullptr;
    for (const auto& attachment : camera->attachments)
        if (const auto* lens = std::get_if<Camera>(&attachment))
            projection = std::get_if<Canvas2D>(&lens->projection);
    if (workspace_view)
        projection = std::get_if<Canvas2D>(&workspace_view->projection);
    if (!projection)
        return fail<CanvasStageOutputFrame>("spatial.invalid_camera", "Canvas Camera is missing");
    frame.camera_zoom = projection->zoom;
    const auto camera_index = static_cast<std::size_t>(camera - stage.nodes.begin());
    const auto& camera_world =
        workspace_view ? workspace_view->world : evaluated.value()[camera_index].transform.world;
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
        const auto vis_override = samples.visibility.find(node.occurrence);
        const bool node_visible =
            vis_override != samples.visibility.end() ? vis_override->second : node.visible;
        visibility.emplace(node.occurrence, node_visible && (!node.parent || parent->second));
        ordering.push_back({node.canvas});
    }
    auto sorted = stage_draw_order(stage.space, ordering);
    if (!sorted)
        return Result<CanvasStageOutputFrame, Diagnostics>::failure(std::move(sorted).error());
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
                draw.text_culled = outside_canvas(draw.corners, target_viewport);
            } else if (const auto* region = std::get_if<InputRegion>(&attachment);
                       region && region->admits_input && admits_input) {
                regions.push_back({node.occurrence, *region, world, *view});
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

namespace {

Vec2 lerp_uv(Vec2 a, Vec2 b, double t)
{
    return {static_cast<float>(std::lerp(double{a.x}, double{b.x}, t)),
            static_cast<float>(std::lerp(double{a.y}, double{b.y}, t))};
}

// Clip the boundary of a potentially concave polygon to a covered raster run.
// Do not use a single clipped polygon: a concave intersection can be disconnected.
template<class Emit>
void visit_clipped_region_edges(std::span<const Vec2> polygon, Rect cell, const Emit& emit)
{
    const auto right = cell.x + cell.width, bottom = cell.y + cell.height;
    const std::array<Vec2, 4> corners{
        {{cell.x, cell.y}, {right, cell.y}, {right, bottom}, {cell.x, bottom}}};
    if (polygon.empty()) {
        for (std::size_t i = 0; i < corners.size(); ++i)
            emit(corners[i], corners[(i + 1) % corners.size()]);
        return;
    }
    // Polygon edges clipped against the cell's four half-planes.
    for (std::size_t i = 0; i < polygon.size(); ++i) {
        const auto a = polygon[i], b = polygon[(i + 1) % polygon.size()];
        double lo = 0, hi = 1;
        const auto clip = [&](double x, double y) {
            if (x < 0 && y < 0)
                return false;
            if (x < 0)
                lo = std::max(lo, x / (x - y));
            else if (y < 0)
                hi = std::min(hi, x / (x - y));
            return lo <= hi;
        };
        if (clip(a.x - cell.x, b.x - cell.x) && clip(right - a.x, right - b.x) &&
            clip(a.y - cell.y, b.y - cell.y) && clip(bottom - a.y, bottom - b.y))
            emit(lerp_uv(a, b, lo), lerp_uv(a, b, hi));
    }
    // Cell edges split at polygon intersections; keep only interior intervals.
    for (std::size_t i = 0; i < corners.size(); ++i) {
        const auto a = corners[i], b = corners[(i + 1) % corners.size()];
        std::array<double, max_input_region_polygon_vertices + 2> splits{};
        std::size_t count = 2;
        splits[1] = 1;
        for (std::size_t j = 0; j < polygon.size(); ++j) {
            const auto c = polygon[j], d = polygon[(j + 1) % polygon.size()];
            const auto c_side = orientation(a, b, c), d_side = orientation(a, b, d);
            if ((c_side < 0 && d_side < 0) || (c_side > 0 && d_side > 0) || c_side == d_side)
                continue;
            const auto p = lerp_uv(c, d, c_side / (c_side - d_side));
            const auto t = a.x != b.x ? (double{p.x} - a.x) / (double{b.x} - a.x)
                                      : (double{p.y} - a.y) / (double{b.y} - a.y);
            if (t > 0 && t < 1)
                splits[count++] = t;
        }
        std::sort(splits.begin(), splits.begin() + count);
        for (std::size_t j = 1; j < count; ++j)
            if (splits[j] > splits[j - 1] &&
                polygon_contains(polygon, lerp_uv(a, b, (splits[j] + splits[j - 1]) / 2)))
                emit(lerp_uv(a, b, splits[j - 1]), lerp_uv(a, b, splits[j]));
    }
}

template<class Emit, class LowerBound>
void visit_region_edges(const InputRegion& region,
                        const std::optional<InputRegionRasterCoverage>& raster, Rect window,
                        const Emit& emit, const LowerBound& lower_bound, const double& best,
                        bool merge_full)
{
    const auto visit_cell = [&](Rect cell) {
        const auto& crop = region.polygon_uv;
        if (region.polygon.empty() || crop == Rect{0, 0, 1, 1}) {
            visit_clipped_region_edges(region.polygon, cell, emit);
            return;
        }
        const auto start = remap_uv(crop, {cell.x, cell.y});
        visit_clipped_region_edges(
            region.polygon, {start.x, start.y, cell.width * crop.width, cell.height * crop.height},
            [&](Vec2 a, Vec2 b) {
                const auto inverse = [&](Vec2 p) {
                    return Vec2{(p.x - crop.x) / crop.width, (p.y - crop.y) / crop.height};
                };
                emit(inverse(a), inverse(b));
            });
    };
    if (!region.alpha_mask && !region.sample_visual_alpha) {
        if (!region.polygon.empty() && region.polygon_uv == Rect{0, 0, 1, 1}) {
            for (std::size_t i = 0; i < region.polygon.size(); ++i)
                emit(region.polygon[i], region.polygon[(i + 1) % region.polygon.size()]);
            return;
        }
        visit_cell({0, 0, 1, 1});
        return;
    }
    if (!raster || !raster->sample || !raster->width || !raster->height ||
        raster->width > UINT16_MAX || raster->height > UINT16_MAX || !std::isfinite(window.x) ||
        !std::isfinite(window.y) || !std::isfinite(window.width) || !std::isfinite(window.height))
        return;
    const auto left = std::max(0.f, window.x), top = std::max(0.f, window.y);
    const auto right = std::min(1.f, window.x + window.width);
    const auto bottom = std::min(1.f, window.y + window.height);
    if (left > right || top > bottom)
        return;
    const auto& uv = region.source_uv;
    const auto start = remap_uv(uv, {left, top}), end = remap_uv(uv, {right, bottom});
    // Include cells touching the search window at a shared edge.
    const auto first = [](float value, std::uint32_t size) {
        return static_cast<std::uint32_t>(
            std::clamp(std::floor(double{value} * size) - 1, 0.0, static_cast<double>(size - 1)));
    };
    const auto last = [](float value, std::uint32_t size) {
        return static_cast<std::uint32_t>(
            std::clamp(std::floor(double{value} * size), 0.0, static_cast<double>(size - 1)));
    };
    const auto x0 = first(start.x, raster->width), x1 = last(end.x, raster->width);
    const auto y0 = first(start.y, raster->height), y1 = last(end.y, raster->height);
    const auto cell_rect = [&](std::uint32_t x, std::uint32_t y, std::uint32_t right,
                               std::uint32_t bottom) -> std::optional<Rect> {
        const auto u0 = std::max(0.0, (static_cast<double>(x) / raster->width - uv.x) / uv.width);
        const auto u1 =
            std::min(1.0, (static_cast<double>(right) / raster->width - uv.x) / uv.width);
        const auto v0 = std::max(0.0, (static_cast<double>(y) / raster->height - uv.y) / uv.height);
        const auto v1 =
            std::min(1.0, (static_cast<double>(bottom) / raster->height - uv.y) / uv.height);
        if (u0 >= u1 || v0 >= v1)
            return std::nullopt;
        return Rect{static_cast<float>(u0), static_cast<float>(v0), static_cast<float>(u1 - u0),
                    static_cast<float>(v1 - v0)};
    };
    // Leaf row runs retain the original exact sampling predicate.
    const auto scan = [&](std::uint32_t left, std::uint32_t top, std::uint32_t right,
                          std::uint32_t bottom, bool full) {
        for (std::uint32_t y = top; y < bottom; ++y) {
            const auto covered = [&](std::uint32_t x) {
                return full ||
                       alpha_admits(
                           region, raster->sample({static_cast<float>((x + .5) / raster->width),
                                                   static_cast<float>((y + .5) / raster->height)}));
            };
            for (std::uint32_t x = left; x < right;) {
                if (!covered(x)) {
                    ++x;
                    continue;
                }
                const auto run = x++;
                while (x < right && covered(x))
                    ++x;
                if (const auto cell = cell_rect(run, y, x, y + 1))
                    visit_cell(*cell);
            }
        }
    };
    constexpr std::uint32_t leaf_side = 16;
    if (std::uint64_t{x1 - x0 + 1} * (y1 - y0 + 1) <= leaf_side * leaf_side) {
        scan(x0, y0, x1 + 1, y1 + 1, false);
        return;
    }
    struct Block {
        std::uint32_t x, y, side;
        double distance;
    };
    const auto bounds = [&](std::uint32_t x, std::uint32_t y, std::uint32_t side) {
        return cell_rect(std::max(x, x0), std::max(y, y0), std::min(x + side, x1 + 1),
                         std::min(y + side, y1 + 1));
    };
    const auto block = [&](std::uint32_t x, std::uint32_t y,
                           std::uint32_t side) -> std::optional<Block> {
        if (x > x1 || y > y1 || x + side <= x0 || y + side <= y0)
            return std::nullopt;
        const auto cell = bounds(x, y, side);
        if (!cell)
            return std::nullopt;
        return Block{x, y, side, lower_bound(*cell)};
    };
    const auto visit = [&](const auto& self, Block current, bool known_full) -> void {
        if (current.distance > best)
            return;
        const auto [x, y, side, _] = current;
        const auto classification = known_full         ? std::optional{true}
                                    : raster->classify ? raster->classify(x, y, side)
                                                       : std::nullopt;
        if (classification == false)
            return;
        // Canvas exact admission has already failed, so the closest point
        // in a solid covered block is on its boundary (or polygon clip).
        // World keeps row edges for visibility tests against opaque geometry.
        if (merge_full && classification == true) {
            if (const auto cell = bounds(x, y, side))
                visit_cell(*cell);
            return;
        }
        if (side <= leaf_side) {
            scan(std::max(x, x0), std::max(y, y0), std::min(x + side, x1 + 1),
                 std::min(y + side, y1 + 1), classification == true);
            return;
        }
        std::array<Block, 4> children{};
        std::size_t count = 0;
        const auto half = side / 2;
        for (const auto dy : {0u, half})
            for (const auto dx : {0u, half})
                if (const auto child = block(x + dx, y + dy, half))
                    children[count++] = *child;
        // Visit the nearest conservative projected bounds first. A later
        // block can only be pruned when its lower bound exceeds a real hit.
        // At most four children: a bounded insertion sort avoids libstdc++'s
        // generic 16-element insertion-sort threshold and its GCC 12/13
        // optimized array-bounds diagnostic on this fixed-size array.
        for (std::size_t i = 1; i < count; ++i) {
            const auto child = children[i];
            auto j = i;
            while (j > 0 &&
                   std::tie(child.distance, child.y, child.x) <
                       std::tie(children[j - 1].distance, children[j - 1].y, children[j - 1].x)) {
                children[j] = children[j - 1];
                --j;
            }
            children[j] = child;
        }
        for (std::size_t i = 0; i < count; ++i)
            self(self, children[i], classification == true);
    };
    if (const auto root = block(0, 0, std::bit_ceil(std::max(raster->width, raster->height))))
        visit(visit, *root, false);
}

// Distance to an expanded screen-space AABB is a conservative lower bound on
// distance to every projected point in the block. Include float-rounding slack
// so an exact tolerance-boundary hit is never rejected by the acceleration.
double projected_bounds_distance(Vec2 pointer, std::span<const Vec2> points)
{
    double min_x = points.front().x, max_x = min_x;
    double min_y = points.front().y, max_y = min_y;
    for (const auto point : points) {
        if (!std::isfinite(point.x) || !std::isfinite(point.y))
            return 0;
        min_x = std::min(min_x, double{point.x});
        max_x = std::max(max_x, double{point.x});
        min_y = std::min(min_y, double{point.y});
        max_y = std::max(max_y, double{point.y});
    }
    const auto slack =
        16 * std::numeric_limits<float>::epsilon() *
        std::max({1., std::abs(min_x), std::abs(max_x), std::abs(min_y), std::abs(max_y)});
    const auto dx = std::max({0., min_x - pointer.x - slack, pointer.x - max_x - slack});
    const auto dy = std::max({0., min_y - pointer.y - slack, pointer.y - max_y - slack});
    return dx * dx + dy * dy;
}

std::array<Vec2, 4> block_corners(Rect cell)
{
    return {{{cell.x, cell.y},
             {cell.x + cell.width, cell.y},
             {cell.x + cell.width, cell.y + cell.height},
             {cell.x, cell.y + cell.height}}};
}

Rect bounds_of_uvs(std::span<const Vec2> points)
{
    auto min_x = points.front().x, max_x = min_x;
    auto min_y = points.front().y, max_y = min_y;
    for (const auto p : points) {
        min_x = std::min(min_x, p.x);
        min_y = std::min(min_y, p.y);
        max_x = std::max(max_x, p.x);
        max_y = std::max(max_y, p.y);
    }
    return {min_x, min_y, max_x - min_x, max_y - min_y};
}

std::array<Vec2, 4> tolerance_corners(Vec2 point, float tolerance)
{
    return {{{point.x - tolerance, point.y - tolerance},
             {point.x + tolerance, point.y - tolerance},
             {point.x + tolerance, point.y + tolerance},
             {point.x - tolerance, point.y + tolerance}}};
}

std::optional<InputRegionRasterCoverage> region_raster(const InputRegionRasterSampler& sampler,
                                                       StageOccurrenceId node,
                                                       const InputRegion& region)
{
    return sampler && (region.alpha_mask || region.sample_visual_alpha) ? sampler(node, region)
                                                                        : std::nullopt;
}

InputRegionRasterSampler exact_raster_adapter(const CanvasAlphaSampler& alpha)
{
    if (!alpha)
        return {};
    return [&alpha](StageOccurrenceId node,
                    const InputRegion& region) -> std::optional<InputRegionRasterCoverage> {
        return InputRegionRasterCoverage{
            0, 0, [&alpha, node, &region](Vec2 uv) { return alpha(node, region, uv); }};
    };
}

} // namespace

std::optional<SpatialHitResult> pick_canvas_output(const CanvasStageOutputFrame& output,
                                                   Vec2 pointer, const CanvasAlphaSampler& alpha)
{
    return pick_canvas_output(output, pointer, exact_raster_adapter(alpha));
}

std::optional<SpatialHitResult> pick_canvas_output(const CanvasStageOutputFrame& output,
                                                   Vec2 pointer,
                                                   const InputRegionRasterSampler& raster)
{
    if (!output.admits_input || !output.viewport.contains(pointer))
        return std::nullopt;
    const CanvasInputTarget* exact_target = nullptr;
    std::optional<SpatialHitResult> exact;
    for (const auto& target : output.regions) {
        if (exact_target &&
            cross_owner_priority(target.region) <= cross_owner_priority(exact_target->region))
            continue;
        const auto inverse = inverse_affine(target.view);
        if (!inverse)
            continue;
        const auto p = transform_point(*inverse, {pointer.x, pointer.y, 0});
        // Geometry supplies the exact source UV before consulting the owning
        // sprite's current alpha sample. Missing samples never admit input.
        auto hit = pick_canvas_region(target.node, target.region, {p.x, p.y}, target.world, 1.0f);
        if (!hit)
            continue;
        if (target.region.alpha_mask || target.region.sample_visual_alpha) {
            const auto coverage = region_raster(raster, target.node, target.region);
            if (!coverage || !coverage->sample || !hit->uv ||
                !alpha_admits(target.region, coverage->sample(*hit->uv)))
                continue;
        }
        exact_target = &target;
        exact = std::move(hit);
    }
    if (exact)
        return exact;

    // Output coordinates are already project reference pixels. Projecting the edge
    // accounts for rotation, shear, nonuniform scale, camera zoom and sub-viewports.
    const CanvasInputTarget* tolerant_target = nullptr;
    std::optional<SpatialHitResult> tolerant;
    for (const auto& target : output.regions) {
        const auto& region = target.region;
        const auto* rect = std::get_if<Rect>(&region.shape);
        if (!rect || !region.admits_input || !valid_region(region) ||
            region.hit_tolerance_px == 0 ||
            (tolerant_target &&
             cross_owner_priority(region) <= cross_owner_priority(tolerant_target->region)))
            continue;
        const auto projected = multiply(target.view, target.world);
        if (!inverse_affine(projected) || !invertible_canvas_projection(projected))
            continue;
        const auto local = [&](Vec2 uv) {
            return Vec3{rect->x + rect->width * uv.x, rect->y + rect->height * uv.y, 0};
        };
        const auto coverage = region_raster(raster, target.node, region);
        auto window = tolerance_corners(pointer, region.hit_tolerance_px);
        const auto det = projected[0] * projected[5] - projected[1] * projected[4];
        for (auto& p : window) {
            const auto x = p.x - projected[12], y = p.y - projected[13];
            p = {((x * projected[5] - y * projected[4]) / det - rect->x) / rect->width,
                 ((projected[0] * y - projected[1] * x) / det - rect->y) / rect->height};
        }
        double best = static_cast<double>(region.hit_tolerance_px) * region.hit_tolerance_px;
        std::optional<Vec2> nearest;
        visit_region_edges(
            region, coverage, bounds_of_uvs(window),
            [&](Vec2 u, Vec2 v) {
                const auto a = transform_point(projected, local(u));
                const auto b = transform_point(projected, local(v));
                const double ax = static_cast<double>(a.x) - pointer.x;
                const double ay = static_cast<double>(a.y) - pointer.y;
                const double dx = static_cast<double>(b.x) - a.x;
                const double dy = static_cast<double>(b.y) - a.y;
                const double length_squared = dx * dx + dy * dy;
                if (!(length_squared > 0 && std::isfinite(length_squared)))
                    return;
                const auto t = std::clamp(-(ax * dx + ay * dy) / length_squared, 0.0, 1.0);
                const auto x = ax + t * dx, y = ay + t * dy;
                const auto distance = x * x + y * y;
                if (distance <= best) {
                    best = distance;
                    nearest = Vec2{static_cast<float>(u.x + t * (v.x - u.x)),
                                   static_cast<float>(u.y + t * (v.y - u.y))};
                }
            },
            [&](Rect cell) {
                auto points = block_corners(cell);
                for (auto& point : points) {
                    const auto projected_point = transform_point(projected, local(point));
                    point = {projected_point.x, projected_point.y};
                }
                return projected_bounds_distance(pointer, points);
            },
            best, true);
        if (!nearest)
            continue;
        const auto p = local(*nearest);
        tolerant_target = &target;
        tolerant = SpatialHitResult{target.node,
                                    region.id,
                                    p,
                                    transform_point(target.world, p),
                                    std::nullopt,
                                    remap_uv(region.source_uv, *nearest),
                                    std::nullopt};
    }
    return tolerant;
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
                      const StageViewOverride* workspace_view)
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
        const auto& b = viewport->bounds;
        target_viewport = {target_viewport.x + b.x * target_viewport.width,
                           target_viewport.y + b.y * target_viewport.height,
                           b.width * target_viewport.width, b.height * target_viewport.height};
        visible = viewport->visible;
        admits_input = visible && viewport->admits_input;
    }
    auto evaluated = evaluate_stage(stage, desired, samples.motion_replace, samples.finite,
                                    samples.motion_additive, samples.disposable);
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
    const auto& projection = workspace_view ? workspace_view->projection : lens->projection;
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
        const auto vis_override = samples.visibility.find(node.occurrence);
        const bool node_visible =
            vis_override != samples.visibility.end() ? vis_override->second : node.visible;
        const bool shown = node_visible && (!node.parent || parent->second);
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
            const bool blended = transparent || transform.local.billboard != Billboard::None;
            ordering.push_back({node.canvas, depth, blended, transform.local.billboard});
            frame.draws.push_back(
                {node.occurrence, attachment_index, std::move(attachment), *world, shape, blended});
        };
        std::vector<WorldInputTarget> regions;
        for (std::size_t i = 0; i < node.attachments.size(); ++i) {
            const auto& attachment = node.attachments[i];
            if (const auto* visual = std::get_if<Visual>(&attachment)) {
                if (visual->base_visible) {
                    const auto& b = visual->bounds;
                    append_draw(i, *visual, b, visual->transparent,
                                {b.x + b.width / 2, b.y + b.height / 2, 0});
                }
            } else if (const auto* mesh = std::get_if<Mesh>(&attachment)) {
                const auto& s = mesh->size;
                const WorldPrimitive shape =
                    mesh->primitive == MeshPrimitive::Plane
                        ? WorldPrimitive{Rect{-s.x / 2, -s.y / 2, s.x, s.y}}
                        : WorldPrimitive{InputBox{{-s.x / 2, -s.y / 2, -s.z / 2},
                                                  {s.x / 2, s.y / 2, s.z / 2}}};
                append_draw(i, *mesh, shape, mesh->transparent || panel.has_value(), {});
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
            } else if (const auto* region = std::get_if<InputRegion>(&attachment);
                       region && admits_input && region->admits_input) {
                regions.push_back({node.occurrence, *region, *world, panel});
            }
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
    return Result::success(std::move(frame));
}

namespace {

std::optional<float> plane_distance(const SpatialRay& ray, const Mat4& inverse)
{
    const auto origin = transform_point(inverse, ray.origin);
    const auto direction = transform_vector(inverse, ray.direction);
    const auto length = std::hypot(direction.x, direction.y, direction.z);
    if (!std::isfinite(length) || std::abs(direction.z) <= 1e-6f * length)
        return std::nullopt;
    const auto distance = -origin.z / direction.z;
    if (!std::isfinite(distance) || distance < ray.minimum_distance ||
        distance > ray.maximum_distance)
        return std::nullopt;
    return distance;
}

float opaque_depth(const WorldStageOutputFrame& output, const SpatialRay& ray)
{
    float depth = std::numeric_limits<float>::infinity();
    for (const auto& draw : output.draws) {
        if (draw.transparent)
            continue;
        const auto hit = std::visit(
            [&](const auto& shape) {
                if constexpr (std::is_same_v<std::decay_t<decltype(shape)>, Rect>)
                    return intersect_rectangle(ray, draw.world, shape);
                else
                    return intersect_box(ray, draw.world, shape.minimum, shape.maximum);
            },
            draw.shape);
        if (hit)
            depth = std::min(depth, hit->distance);
    }
    return depth;
}

// Clip before dividing by W, including the viewport and near/far planes.
std::optional<std::array<Vec2, 2>> project_region_edge(const Mat4& matrix, Rect viewport, Vec3 a,
                                                       Vec3 b)
{
    const auto clip = [&](Vec3 p) {
        const auto xyz = transform_point(matrix, p);
        return std::array<double, 4>{
            xyz.x, xyz.y, xyz.z, matrix[3] * p.x + matrix[7] * p.y + matrix[11] * p.z + matrix[15]};
    };
    const auto start = clip(a), end = clip(b);
    if (!std::ranges::all_of(start, [](double v) { return std::isfinite(v); }) ||
        !std::ranges::all_of(end, [](double v) { return std::isfinite(v); }))
        return std::nullopt;
    double lo = 0, hi = 1;
    const auto plane = [&](double x, double y) {
        if (x < 0 && y < 0)
            return false;
        if (x < 0)
            lo = std::max(lo, x / (x - y));
        else if (y < 0)
            hi = std::min(hi, x / (x - y));
        return lo <= hi;
    };
    if (!plane(start[3] - 1e-6, end[3] - 1e-6))
        return std::nullopt;
    for (std::size_t i = 0; i < 3; ++i)
        if (!plane(start[3] + start[i], end[3] + end[i]) ||
            !plane(start[3] - start[i], end[3] - end[i]))
            return std::nullopt;
    const auto screen = [&](double t) {
        const auto x = std::lerp(start[0], end[0], t);
        const auto y = std::lerp(start[1], end[1], t);
        const auto w = std::lerp(start[3], end[3], t);
        return Vec2{static_cast<float>(viewport.x + (x / w + 1) * viewport.width / 2),
                    static_cast<float>(viewport.y + (1 - y / w) * viewport.height / 2)};
    };
    return std::array{screen(lo), screen(hi)};
}

std::optional<SpatialHitResult> tolerant_world_region(const WorldStageOutputFrame& output,
                                                      const WorldInputTarget& target, Vec2 pointer,
                                                      const SpatialRay& pointer_ray,
                                                      float occlusion,
                                                      const InputRegionRasterSampler& raster)
{
    const auto& region = target.region;
    const auto* rect = std::get_if<Rect>(&region.shape);
    const auto inverse = inverse_affine(target.world);
    if (!rect || !inverse || !region.admits_input || !valid_region(region) ||
        region.hit_tolerance_px <= 0 || target.panel_bounds)
        return std::nullopt;
    // Do not reach around a foreground opaque object using click forgiveness.
    const auto pointer_distance = plane_distance(pointer_ray, *inverse);
    if (std::isfinite(occlusion) &&
        (!pointer_distance || *pointer_distance > occlusion + 1e-5f * std::max(1.f, occlusion)))
        return std::nullopt;
    const auto matrix =
        multiply(multiply(output.matrices.projection, output.matrices.view), target.world);
    const auto local = [&](Vec2 uv) {
        return Vec3{rect->x + uv.x * rect->width, rect->y + (1 - uv.y) * rect->height, 0};
    };
    const auto coverage = region_raster(raster, target.node, region);
    Rect search{0, 0, 1, 1};
    if (coverage) {
        auto window = tolerance_corners(pointer, region.hit_tolerance_px);
        bool bounded = true;
        for (auto& p : window) {
            p.x = std::clamp(p.x, output.viewport.x, output.viewport.x + output.viewport.width);
            p.y = std::clamp(p.y, output.viewport.y, output.viewport.y + output.viewport.height);
            const auto ray = camera_ray(output.projection, output.camera_world, output.viewport, p);
            const auto depth = ray ? plane_distance(*ray, *inverse) : std::nullopt;
            if (!ray || !depth) {
                // A frustum/plane crossing can make the projected window unbounded.
                // Use the full mask rather than underestimating its visible coverage.
                bounded = false;
                break;
            }
            const Vec3 world{ray->origin.x + *depth * ray->direction.x,
                             ray->origin.y + *depth * ray->direction.y,
                             ray->origin.z + *depth * ray->direction.z};
            const auto position = transform_point(*inverse, world);
            p = {(position.x - rect->x) / rect->width, 1 - (position.y - rect->y) / rect->height};
        }
        if (bounded)
            search = bounds_of_uvs(window);
    }
    double best = static_cast<double>(region.hit_tolerance_px) * region.hit_tolerance_px;
    std::optional<SpatialHitResult> result;
    visit_region_edges(
        region, coverage, search,
        [&](Vec2 u, Vec2 v) {
            const auto segment = project_region_edge(matrix, output.viewport, local(u), local(v));
            if (!segment)
                return;
            const auto a = (*segment)[0], b = (*segment)[1];
            const double dx = static_cast<double>(b.x) - a.x, dy = static_cast<double>(b.y) - a.y;
            const double ax = static_cast<double>(a.x) - pointer.x;
            const double ay = static_cast<double>(a.y) - pointer.y;
            const double length_squared = dx * dx + dy * dy;
            if (!(length_squared > 0 && std::isfinite(length_squared)))
                return;
            const auto t = std::clamp(-(ax * dx + ay * dy) / length_squared, 0.0, 1.0);
            const auto x = ax + t * dx, y = ay + t * dy;
            const auto distance_squared = x * x + y * y;
            if (distance_squared > best)
                return;
            const Vec2 nearest{std::clamp(static_cast<float>(pointer.x + x), output.viewport.x,
                                          output.viewport.x + output.viewport.width),
                               std::clamp(static_cast<float>(pointer.y + y), output.viewport.y,
                                          output.viewport.y + output.viewport.height)};
            const auto sample =
                camera_ray(output.projection, output.camera_world, output.viewport, nearest);
            if (!sample)
                return;
            const auto depth = plane_distance(*sample, *inverse);
            if (!depth)
                return;
            const auto blocker = opaque_depth(output, *sample);
            if (*depth > blocker + 1e-5f * std::max(1.f, blocker))
                return;
            const Vec3 world{sample->origin.x + *depth * sample->direction.x,
                             sample->origin.y + *depth * sample->direction.y,
                             sample->origin.z + *depth * sample->direction.z};
            auto point = transform_point(*inverse, world);
            point.z = 0;
            const Vec2 uv{std::clamp((point.x - rect->x) / rect->width, 0.f, 1.f),
                          std::clamp(1 - (point.y - rect->y) / rect->height, 0.f, 1.f)};
            const auto length = std::hypot((*inverse)[2], (*inverse)[6], (*inverse)[10]);
            if (!(length > 0 && std::isfinite(length)))
                return;
            best = distance_squared;
            result = SpatialHitResult{
                target.node,
                region.id,
                point,
                world,
                *depth,
                remap_uv(region.source_uv, uv),
                Vec3{(*inverse)[2] / length, (*inverse)[6] / length, (*inverse)[10] / length}};
        },
        [&](Rect cell) {
            auto points = block_corners(cell);
            for (auto& point : points) {
                const auto position = local(point);
                const auto xyz = transform_point(matrix, position);
                const auto w = matrix[3] * position.x + matrix[7] * position.y +
                               matrix[11] * position.z + matrix[15];
                // A rectangle crossing the perspective singularity is not
                // bounded by its projected corners. Keep the exact fallback.
                if (!(w > 1e-6f && std::isfinite(w)))
                    return 0.;
                point = {static_cast<float>(output.viewport.x +
                                            (double{xyz.x} / w + 1) * output.viewport.width / 2),
                         static_cast<float>(output.viewport.y +
                                            (1 - double{xyz.y} / w) * output.viewport.height / 2)};
            }
            return projected_bounds_distance(pointer, points);
        },
        best, false);
    return result;
}

} // namespace

std::optional<SpatialHitResult> pick_world_output(const WorldStageOutputFrame& output, Vec2 pointer,
                                                  const CanvasAlphaSampler& alpha)
{
    return pick_world_output(output, pointer, exact_raster_adapter(alpha));
}

std::optional<SpatialHitResult> pick_world_output(const WorldStageOutputFrame& output, Vec2 pointer,
                                                  const InputRegionRasterSampler& raster)
{
    if (!output.admits_input || !output.viewport.contains(pointer))
        return std::nullopt;
    const auto ray = camera_ray(output.projection, output.camera_world, output.viewport, pointer);
    if (!ray)
        return std::nullopt;
    std::vector<SpatialPickCandidate> candidates;
    for (const auto& target : output.regions) {
        auto hit = pick_input_region(target.node, target.region, *ray, target.world, 1.0f);
        if (!hit)
            continue;
        if (target.region.alpha_mask || target.region.sample_visual_alpha) {
            const auto coverage = region_raster(raster, target.node, target.region);
            if (!coverage || !coverage->sample || !hit->uv ||
                !alpha_admits(target.region, coverage->sample(*hit->uv)))
                continue;
        }
        if (target.panel_bounds) {
            const auto panel = intersect_rectangle(*ray, target.world, *target.panel_bounds);
            if (!panel)
                continue;
            hit->uv = panel->uv;
        }
        candidates.push_back({hit, *hit->ray_distance, false, cross_owner_priority(target.region)});
    }
    const auto occlusion = opaque_depth(output, *ray);
    if (std::isfinite(occlusion))
        candidates.push_back({std::nullopt, occlusion, true});
    if (const auto exact = pick_world_hit(candidates))
        return exact;
    candidates.clear();
    for (const auto& target : output.regions)
        if (auto hit = tolerant_world_region(output, target, pointer, *ray, occlusion, raster))
            candidates.push_back(
                {hit, *hit->ray_distance, false, cross_owner_priority(target.region)});
    return pick_world_hit(candidates);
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
                        else if constexpr (std::is_same_v<O, DynamicInteractableMotionOccurrence>)
                            return {{},
                                    {stage_semantic_node("interactable-dynamic",
                                                         occurrence.interactable)}};
                        else
                            return {{},
                                    {stage_semantic_node("interactable-fallback",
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
            // Finite Material sampling currently addresses Sprite applications.
            // Matching names on unrelated Materials are not eligible.
            if (std::ranges::none_of(node.attachments, [&](const auto& attachment) {
                    const auto* visual = std::get_if<Visual>(&attachment);
                    return visual && visual->material &&
                           visual->material->material == target.material;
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

bool stage_has_visible_viewport(const MountedStage& stage)
{
    return std::ranges::any_of(stage.outputs, [](const auto& output) {
        const auto* viewport = std::get_if<ViewportOutput>(&output.target);
        return viewport && viewport->visible;
    });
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
        if (!stage_node_visible(stage, *node))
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

std::optional<compiled::ResolvedHotspotTarget>
room_composition_signal_target(const CompiledProject& project,
                               const MountedCompositionSignal& signal,
                               const CurrentRoomPresentationOwner& current)
{
    const auto* spatial = project.spatial();
    if (!spatial)
        return std::nullopt;
    const auto mounts = spatial->room_mounts.find(current.room);
    if (mounts == spatial->room_mounts.end())
        return std::nullopt;
    const auto mount = std::ranges::find_if(mounts->second, [&](const auto& candidate) {
        return normalize_room_stage_mount(*spatial, PresentationOwner{current}, candidate.slot) ==
               signal.instance.mount;
    });
    if (mount == mounts->second.end())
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

} // namespace noveltea::core
