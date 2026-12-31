#include "model_mouth_mask.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace noveltea::authoring {
namespace {
using namespace core;

enum class Region : std::uint8_t {
    Mouth,
    Blink
};

// Displacement as a fraction of the mesh's largest displacement in that region.
// Coverage ramps from the first value to the second.
constexpr std::array mouth_ramp{0.01f, 0.10f};
constexpr std::array blink_ramp{0.01f, 0.05f};

std::optional<Region> region_from_name(std::string_view source)
{
    // Exporters may qualify a target with its blendshape group ("Group.Target").
    const auto dot = source.rfind('.');
    std::string name(dot == std::string_view::npos ? source : source.substr(dot + 1));
    std::ranges::transform(name, name.begin(), [](char c) {
        return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    });
    for (const auto* hint : {"blink", "eye_close", "eyeclose", "eyesclosed", "eyes_closed"})
        if (name.find(hint) != std::string::npos)
            return Region::Blink;
    for (const auto* prefix : {"fcl_mth_", "mouth", "jaw", "tongue", "lip", "viseme"})
        if (name.starts_with(prefix))
            return Region::Mouth;
    constexpr std::array<std::string_view, 15> vrchat_visemes{
        "v_sil", "v_pp", "v_ff", "v_th", "v_dd", "v_kk", "v_ch", "v_ss",
        "v_nn",  "v_rr", "v_aa", "v_e",  "v_ih", "v_oh", "v_ou"};
    if (std::ranges::find(vrchat_visemes, name) != vrchat_visemes.end())
        return Region::Mouth;
    return {};
}

std::optional<Region> region_from_expression(std::string_view name)
{
    for (const auto* vowel : {"aa", "ih", "ou", "ee", "oh"})
        if (name == vowel)
            return Region::Mouth;
    return region_from_name(name);
}

struct TargetInfluence {
    float mouth = 0;
    float blink = 0;
};

std::vector<std::vector<TargetInfluence>> target_influences(const PreparedModel& model)
{
    std::vector<std::vector<TargetInfluence>> result;
    const auto include = [](TargetInfluence& target, Region region, float weight) {
        auto& influence = region == Region::Mouth ? target.mouth : target.blink;
        influence = std::max(influence, std::abs(weight));
    };
    for (const auto& mesh : model.meshes) {
        auto& targets = result.emplace_back(mesh.morph_targets.size());
        for (std::size_t t = 0; t < targets.size(); ++t)
            if (const auto region = region_from_name(mesh.morph_targets[t].name))
                include(targets[t], *region, 1);
    }
    if (model.vrm)
        for (const auto& [name, expression] : model.vrm->expressions)
            if (const auto region = region_from_expression(name))
                for (const auto& bind : expression.morph_binds)
                    include(result[*model.nodes[bind.node].mesh][bind.target], *region,
                            bind.weight);
    for (auto& targets : result)
        for (auto& target : targets)
            if (target.blink > 0)
                target.mouth = 0;
    return result;
}

float coverage(float displacement, float largest, const std::array<float, 2>& ramp)
{
    return largest > 0
               ? std::clamp((displacement / largest - ramp[0]) / (ramp[1] - ramp[0]), 0.f, 1.f)
               : 0.f;
}

void prepare_mesh(PreparedModelMesh& mesh, const std::vector<TargetInfluence>& targets)
{
    if (std::ranges::none_of(targets, [](const auto& target) { return target.mouth > 0; }))
        return;
    // Coincident vertices share one value, so attenuation cannot open UV, normal or
    // material seams.
    struct Point {
        float mouth = 0;
        float blink = 0;
        float neighbor_sum = 0;
        std::size_t neighbors = 0;
    };
    std::map<std::array<float, 3>, std::size_t> welds;
    std::vector<Point> points;
    std::vector<std::vector<std::size_t>> vertex_points;
    float largest_mouth = 0, largest_blink = 0;
    for (const auto& primitive : mesh.primitives) {
        auto& indices = vertex_points.emplace_back();
        indices.reserve(primitive.vertices.size());
        for (const auto& vertex : primitive.vertices) {
            const auto [it, inserted] = welds.try_emplace(vertex.position, points.size());
            if (inserted)
                points.emplace_back();
            indices.push_back(it->second);
        }
        for (std::size_t t = 0; t < targets.size(); ++t) {
            if (targets[t].mouth <= 0 && targets[t].blink <= 0)
                continue;
            for (const auto& delta : primitive.morph_deltas[t]) {
                const auto distance =
                    std::hypot(delta.position[0], delta.position[1], delta.position[2]);
                auto& point = points[indices[delta.vertex]];
                point.mouth = std::max(point.mouth, distance * targets[t].mouth);
                point.blink = std::max(point.blink, distance * targets[t].blink);
                largest_mouth = std::max(largest_mouth, point.mouth);
                largest_blink = std::max(largest_blink, point.blink);
            }
        }
    }
    for (auto& point : points) {
        point.blink = coverage(point.blink, largest_blink, blink_ramp);
        point.mouth = coverage(point.mouth, largest_mouth, mouth_ramp) * (1 - point.blink);
    }
    for (std::size_t p = 0; p < mesh.primitives.size(); ++p) {
        const auto& indices = mesh.primitives[p].indices;
        for (std::size_t i = 0; i < indices.size(); i += 3)
            for (std::size_t corner = 0; corner < 3; ++corner) {
                auto& point = points[vertex_points[p][indices[i + corner]]];
                for (std::size_t other = 1; other < 3; ++other) {
                    point.neighbor_sum +=
                        points[vertex_points[p][indices[i + (corner + other) % 3]]].mouth;
                    ++point.neighbors;
                }
            }
    }
    for (std::size_t p = 0; p < mesh.primitives.size(); ++p) {
        auto& mask = mesh.primitives[p].mouth_mask;
        mask.reserve(vertex_points[p].size());
        for (const auto index : vertex_points[p]) {
            const auto& point = points[index];
            const auto feather =
                point.neighbors ? point.neighbor_sum / static_cast<float>(point.neighbors) : 0;
            // Feathering must not spread coverage back onto the eyelids.
            const auto value = std::max(point.mouth, feather * (1 - point.blink));
            mask.push_back(static_cast<std::uint8_t>(std::lround(value * 255)));
        }
        if (std::ranges::none_of(mask, [](auto value) { return value != 0; }))
            mask = {};
    }
}
} // namespace

void prepare_mouth_masks(PreparedModel& model)
{
    const auto influences = target_influences(model);
    for (std::size_t m = 0; m < model.meshes.size(); ++m)
        prepare_mesh(model.meshes[m], influences[m]);
}

} // namespace noveltea::authoring
