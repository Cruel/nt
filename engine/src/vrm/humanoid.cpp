#include "noveltea/vrm/humanoid.hpp"

#include "pose_math.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace noveltea::vrm {
using namespace core;
using namespace detail;
namespace {
float weight(float value) { return std::isfinite(value) ? std::clamp(value, 0.f, 1.f) : 0.f; }
enum class Group {
    None,
    Blink,
    LookAt,
    Mouth
};
Group expression_group(std::string_view name)
{
    if (name == "blink" || name == "blinkLeft" || name == "blinkRight")
        return Group::Blink;
    if (name == "lookUp" || name == "lookDown" || name == "lookLeft" || name == "lookRight")
        return Group::LookAt;
    if (name == "aa" || name == "ih" || name == "ou" || name == "ee" || name == "oh")
        return Group::Mouth;
    return Group::None;
}
float range_map(float degrees, const PreparedLookAtRangeMap& range)
{
    const float magnitude = std::abs(degrees);
    if (magnitude == 0)
        return 0;
    const float fraction =
        range.input_max_degrees > 0 ? std::min(1.f, magnitude / range.input_max_degrees) : 1.f;
    return std::copysign(fraction * range.output_scale, degrees);
}
} // namespace

const PreparedHumanoidBone* find_bone(const PreparedHumanoidRig& rig, std::string_view name)
{
    const auto found = rig.bones.find(name);
    return found == rig.bones.end() ? nullptr : &found->second;
}
bool is_required_bone(std::string_view name)
{
    return std::ranges::find(required_humanoid_bones, name) != required_humanoid_bones.end();
}
bool is_optional_bone(std::string_view name)
{
    return std::ranges::find(humanoid_bone_names, name) != humanoid_bone_names.end() &&
           !is_required_bone(name);
}
bool has_positive_rest_scales(const PreparedModel& model, const PreparedHumanoidRig& rig)
{
    const auto n = model.nodes.size();
    const auto h = hierarchy(model);
    if (!h)
        return false;
    std::vector<bool> checked(n);
    for (const auto& [name, bone] : rig.bones) {
        if (bone.node >= n ||
            std::ranges::find(humanoid_bone_names, name) == humanoid_bone_names.end() ||
            !valid_rotation(bone.rest_local_orientation) ||
            !valid_rotation(bone.rest_world_orientation))
            return false;
        for (auto i = static_cast<std::size_t>(bone.node); i != n && !checked[i];
             i = h->parents[i]) {
            const auto rest = rest_transform(model.nodes[i]);
            if (!rest || !(rest->scale.x > 0 && rest->scale.y > 0 && rest->scale.z > 0) ||
                !std::isfinite(rest->scale.x) || !std::isfinite(rest->scale.y) ||
                !std::isfinite(rest->scale.z))
                return false;
            checked[i] = true;
        }
    }
    return true;
}

std::optional<NodeOverrides> retarget(const PreparedModel& source, const PreparedModel& target,
                                      std::span<const TransformOverride> sampled)
{
    if (!source.vrma || !target.vrm || sampled.size() != source.nodes.size())
        return std::nullopt;
    const auto& src = source.vrma->humanoid;
    const auto& dst = target.vrm->humanoid;
    for (const auto name : required_humanoid_bones)
        if (!find_bone(src, name) || !find_bone(dst, name))
            return std::nullopt;
    if (!has_positive_rest_scales(source, src) || !has_positive_rest_scales(target, dst))
        return std::nullopt;
    NodeOverrides result(target.nodes.size());
    for (const auto& [name, sb] : src.bones) {
        const auto* db = find_bone(dst, name);
        if (!db)
            continue;
        const auto& sample = sampled[sb.node];
        auto& output = result[db->node];
        if (sample.rotation) {
            if (!valid_rotation(*sample.rotation))
                return std::nullopt;
            const auto delta =
                product(conjugate(unit(sb.rest_local_orientation)), unit(*sample.rotation));
            output.rotation =
                unit(product(db->rest_local_orientation, reorient(delta, sb.rest_world_orientation,
                                                                  db->rest_world_orientation)));
        }
        if (name == "hips" && sample.position) {
            const auto sr = rest_transform(source.nodes[sb.node]);
            const auto dr = rest_transform(target.nodes[db->node]);
            if (!sr || !dr)
                return std::nullopt;
            const float ratio =
                src.rest_hips_height > 1e-4f ? dst.rest_hips_height / src.rest_hips_height : 1.f;
            if (!std::isfinite(ratio) || !finite(*sample.position))
                return std::nullopt;
            const auto sh = hierarchy(source), dh = hierarchy(target);
            if (!sh || !dh)
                return std::nullopt;
            const auto inverse = inverse_affine(rest_parent_world(target, *dh, db->node));
            if (!inverse)
                return std::nullopt;
            const auto world_delta = transform_vector(rest_parent_world(source, *sh, sb.node),
                                                      sub(*sample.position, sr->position));
            const auto delta = transform_vector(*inverse, scaled(world_delta, ratio));
            output.position = add(dr->position, delta);
            if (!finite(*output.position))
                return std::nullopt;
        }
    }
    return result;
}

bool blink_blocked(const PreparedVrm& vrm, const ExpressionWeights& desired,
                   CharacterExpressionBlinkPolicy blink_policy)
{
    if (blink_policy == CharacterExpressionBlinkPolicy::Block)
        return true;
    if (blink_policy == CharacterExpressionBlinkPolicy::Allow)
        return false;
    for (const auto& [name, expression] : vrm.expressions) {
        if (expression_group(name) == Group::Blink ||
            expression.override_blink != ModelExpressionOverride::Block)
            continue;
        const auto found = desired.find(name);
        if (found != desired.end() && weight(found->second) > 0.f)
            return true;
    }
    return false;
}

ExpressionResult evaluate_expressions(const PreparedVrm& vrm, const ExpressionWeights& desired,
                                      CharacterExpressionBlinkPolicy blink_policy,
                                      bool ignore_override_mouth,
                                      const ExpressionWeights& automatic)
{
    struct Attenuation {
        float blend = 0;
        bool blocked = false;
        void add(ModelExpressionOverride mode, float w)
        {
            if (mode == ModelExpressionOverride::Block && w > 0)
                blocked = true;
            if (mode == ModelExpressionOverride::Blend)
                blend += w;
        }
        float multiplier() const { return blocked ? 0.f : 1.f - weight(blend); }
    };
    std::array<Attenuation, 4> attenuation{};
    if (blink_policy == CharacterExpressionBlinkPolicy::Block)
        attenuation[1].blocked = true;
    ExpressionResult result;
    for (const auto& [name, expression] : vrm.expressions) {
        const auto found = desired.find(name);
        const float w = found == desired.end() ? 0.f : weight(found->second);
        result.weights.emplace(name, w);
        const auto group = expression_group(name);
        if (group != Group::Blink && blink_policy == CharacterExpressionBlinkPolicy::Inherit)
            attenuation[1].add(expression.override_blink, w);
        if (group != Group::LookAt)
            attenuation[2].add(expression.override_look_at, w);
        if (group != Group::Mouth && !ignore_override_mouth)
            attenuation[3].add(expression.override_mouth, w);
    }
    for (const auto& [name, expression] : vrm.expressions) {
        auto found = result.weights.find(name);
        float& w = found->second;
        const auto arbitrate = [&](float value) {
            value *= attenuation[static_cast<std::size_t>(expression_group(name))].multiplier();
            return !expression.is_binary ? value : value >= 0.5f ? 1.f : 0.f;
        };
        w = arbitrate(w);
        if (w == 0)
            continue;
        for (const auto& bind : expression.morph_binds)
            result.morphs[{bind.node, bind.target}] += w * bind.weight;
        if (const auto source = automatic.find(name); source != automatic.end())
            if (const auto part = std::min(w, arbitrate(weight(source->second))); part > 0)
                for (const auto& bind : expression.morph_binds)
                    result.automatic_morphs[{bind.node, bind.target}] += part * bind.weight;
        for (const auto& bind : expression.color_binds)
            result.colors.push_back({&bind, w});
        for (const auto& bind : expression.texture_binds)
            result.textures.push_back({&bind, w});
    }
    return result;
}

std::optional<std::map<std::uint32_t, ModelMaterialExpressionSample>>
sample_expression_materials(const PreparedModel& model, const ExpressionResult& expressions)
{
    std::map<std::uint32_t, ModelMaterialExpressionSample> result;
    const auto rgba = [](Vec3 v) { return std::array<float, 4>{v.x, v.y, v.z, 1.f}; };
    for (const auto& weighted : expressions.colors) {
        const auto& bind = *weighted.bind;
        if (bind.material >= model.materials.size())
            return std::nullopt;
        const auto& material = model.materials[bind.material];
        std::array<float, 4> base;
        switch (bind.type) {
        case ModelExpressionColor::Color:
            base = material.base_color;
            break;
        case ModelExpressionColor::EmissionColor:
            base = {material.emissive_factor[0], material.emissive_factor[1],
                    material.emissive_factor[2], 1.f};
            break;
        case ModelExpressionColor::ShadeColor:
        case ModelExpressionColor::MatcapColor:
        case ModelExpressionColor::RimColor:
        case ModelExpressionColor::OutlineColor:
            if (!material.mtoon)
                continue;
            if (bind.type == ModelExpressionColor::ShadeColor)
                base = rgba(material.mtoon->shade_color);
            else if (bind.type == ModelExpressionColor::MatcapColor)
                base = rgba(material.mtoon->matcap_factor);
            else if (bind.type == ModelExpressionColor::RimColor)
                base = rgba(material.mtoon->parametric_rim_color);
            else
                base = rgba(material.mtoon->outline_color);
            break;
        default:
            return std::nullopt;
        }
        auto& value = result[bind.material].colors[static_cast<std::size_t>(bind.type)];
        if (!value)
            value = base;
        const auto count = bind.type == ModelExpressionColor::Color ? 4u : 3u;
        for (std::size_t i = 0; i < count; ++i) {
            (*value)[i] += (bind.target_value[i] - base[i]) * weighted.weight;
            if (!std::isfinite((*value)[i]))
                return std::nullopt;
        }
    }
    for (const auto& weighted : expressions.textures) {
        const auto& bind = *weighted.bind;
        if (bind.material >= model.materials.size())
            return std::nullopt;
        const auto slot =
            model.materials[bind.material].base_color_texture.value_or(PreparedModelTextureSlot{});
        const std::array<float, 4> base{slot.offset[0], slot.offset[1], slot.scale[0],
                                        slot.scale[1]};
        const std::array<float, 4> target{bind.offset.x, bind.offset.y, bind.scale.x, bind.scale.y};
        auto& value = result[bind.material].uv_transform;
        if (!value)
            value = base;
        for (std::size_t i = 0; i < base.size(); ++i) {
            (*value)[i] += (target[i] - base[i]) * weighted.weight;
            if (!std::isfinite((*value)[i]))
                return std::nullopt;
        }
    }
    // Color factors cannot become negative. Preserve HDR emission, while
    // normalized color factors and alpha stay within their physical range.
    for (auto& [slot, sample] : result)
        for (std::size_t i = 0; i < sample.colors.size(); ++i)
            if (auto& color = sample.colors[i]; color)
                for (auto& component : *color)
                    component = i == static_cast<std::size_t>(ModelExpressionColor::EmissionColor)
                                    ? std::max(0.f, component)
                                    : std::clamp(component, 0.f, 1.f);
    return result;
}

std::optional<LookAtResult> evaluate_look_at(const PreparedVrm& vrm, const Mat4& head,
                                             Quaternion head_orientation, Vec3 target,
                                             ModelGazeEyeOffset eye_offset_deg)
{
    const auto* head_bone = find_bone(vrm.humanoid, "head");
    if (!vrm.look_at || !head_bone || !valid_rotation(head_orientation) ||
        !valid_rotation(head_bone->rest_world_orientation) ||
        !std::isfinite(eye_offset_deg.yaw_deg) || !std::isfinite(eye_offset_deg.pitch_deg))
        return std::nullopt;
    const auto& look = *vrm.look_at;
    const auto origin = transform_point(head, look.offset_from_head);
    const auto orientation =
        product(unit(head_orientation), conjugate(unit(head_bone->rest_world_orientation)));
    const auto v = rotate(conjugate(orientation),
                          {target.x - origin.x, target.y - origin.y, target.z - origin.z});
    if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z))
        return std::nullopt;
    LookAtResult result;
    constexpr float degrees = 180.f / std::numbers::pi_v<float>;
    if (std::hypot(v.x, v.y, v.z) > 1e-8f) {
        result.yaw_degrees = std::atan2(v.x, v.z) * degrees;
        result.pitch_degrees = std::atan2(-v.y, std::hypot(v.x, v.z)) * degrees;
    }
    // Apply additive eye offset before VRM RangeMap clamping.
    result.yaw_degrees += std::clamp(eye_offset_deg.yaw_deg, -model_gaze_eye_offset_limit_deg,
                                     model_gaze_eye_offset_limit_deg);
    result.pitch_degrees += std::clamp(eye_offset_deg.pitch_deg, -model_gaze_eye_offset_limit_deg,
                                       model_gaze_eye_offset_limit_deg);
    const float yaw = result.yaw_degrees, pitch = result.pitch_degrees;
    const float mapped_pitch = range_map(pitch, pitch > 0 ? look.vertical_down : look.vertical_up);
    if (look.type == ModelLookAtType::Expression) {
        const float horizontal = range_map(yaw, look.horizontal_outer);
        result.expressions = {{"lookLeft", weight(horizontal)},
                              {"lookRight", weight(-horizontal)},
                              {"lookUp", weight(-mapped_pitch)},
                              {"lookDown", weight(mapped_pitch)}};
    } else {
        for (const auto name : {"leftEye", "rightEye"}) {
            const auto* eye = find_bone(vrm.humanoid, name);
            if (!eye)
                continue;
            if (!valid_rotation(eye->rest_local_orientation) ||
                !valid_rotation(eye->rest_world_orientation))
                return std::nullopt;
            const bool outer = (std::string_view(name) == "leftEye") == (yaw > 0);
            const float mapped_yaw =
                range_map(yaw, outer ? look.horizontal_outer : look.horizontal_inner);
            const auto delta = euler_yxz_degrees({mapped_pitch, mapped_yaw, 0});
            result.eye_rotations.emplace(
                eye->node, unit(product(eye->rest_local_orientation,
                                        reorient(delta, {}, eye->rest_world_orientation))));
        }
    }
    return result;
}
} // namespace noveltea::vrm
