#include "noveltea/core/stage_parameter.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <span>

namespace noveltea::core {
namespace {
namespace registry = stage_node_registry;

std::span<const double> components(const StageParameterValue& value) noexcept
{
    if (const auto* number = std::get_if<double>(&value))
        return {number, 1};
    if (const auto* pair = std::get_if<std::array<double, 2>>(&value))
        return *pair;
    return *std::get_if<StageRgb>(&value);
}

std::span<double> components(StageParameterValue& value) noexcept
{
    if (auto* number = std::get_if<double>(&value))
        return {number, 1};
    if (auto* pair = std::get_if<std::array<double, 2>>(&value))
        return *pair;
    return *std::get_if<StageRgb>(&value);
}
} // namespace

const registry::ParameterDescriptor*
stage_parameter_descriptor(std::string_view path, registry::ParameterWriter writer) noexcept
{
    return registry::resolve_parameter_path(path, writer).descriptor;
}

bool valid_stage_parameter(std::string_view path, const StageParameterValue& value,
                           registry::ParameterWriter writer) noexcept
{
    const auto* descriptor = stage_parameter_descriptor(path, writer);
    if (!descriptor || !registry::parameter_accepts(*descriptor, components(value)))
        return false;
    // Attachments store floats, so the rounded value must stay in the domain as well.
    std::array<double, 3> stored{};
    const auto source = components(value);
    for (std::size_t i = 0; i < source.size(); ++i) {
        if (std::abs(source[i]) > std::numeric_limits<float>::max())
            return false;
        stored[i] = static_cast<float>(source[i]);
    }
    return registry::parameter_accepts(*descriptor, std::span(stored).first(source.size()));
}

bool valid_stage_parameters(const StageParameterOverride& patch,
                            registry::ParameterWriter writer) noexcept
{
    return std::ranges::all_of(patch, [&](const auto& item) {
        return valid_stage_parameter(item.first, item.second, writer);
    });
}

StageParameterValue constrain_stage_parameter(std::string_view path, StageParameterValue value,
                                              const StageParameterValue& fallback)
{
    const auto* item = stage_parameter_descriptor(path, registry::ParameterWriter::authored);
    if (!item || value.index() != fallback.index())
        return fallback;
    constexpr double limit = std::numeric_limits<float>::max();
    // The smallest step above an exclusive bound that still survives float storage.
    constexpr double step = 1e-6;
    const double low = std::max(item->minimum, -limit) + (item->exclusive_minimum ? step : 0);
    const double high = std::min(item->maximum, limit);
    for (double& component : components(value)) {
        if (!std::isfinite(component))
            return fallback;
        component = std::clamp(component, low, high);
    }
    return valid_stage_parameter(path, value, registry::ParameterWriter::authored) ? value
                                                                                   : fallback;
}

StageParameterValue add_stage_parameter(const StageParameterValue& base,
                                        const StageParameterValue& delta) noexcept
{
    auto result = base;
    if (base.index() == delta.index()) {
        const auto added = components(delta);
        const auto target = components(result);
        for (std::size_t i = 0; i < target.size(); ++i)
            target[i] += added[i];
    }
    return result;
}

void merge_stage_parameters(StageParameterOverride& target, const StageParameterOverride& patch)
{
    for (const auto& [path, value] : patch)
        target.insert_or_assign(path, value);
}

} // namespace noveltea::core
