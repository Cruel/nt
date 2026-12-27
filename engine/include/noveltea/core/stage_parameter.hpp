#pragma once
#ifndef NOVELTEA_CORE_STAGE_PARAMETER_HPP
#define NOVELTEA_CORE_STAGE_PARAMETER_HPP

#include "noveltea/core/stage_node_attachment_registry.generated.hpp"

#include <array>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <variant>

namespace noveltea::core {

// Opaque sRGB components from 0 to 1.
using StageRgb = std::array<double, 3>;
using StageParameterValue = std::variant<double, std::array<double, 2>, StageRgb>;
// Sparse Compositing and Deformation values, keyed by canonical parameter path such as
// "compositing.mask.cutoff" or "deformation.sway.amplitude".
using StageParameterOverride = std::map<std::string, StageParameterValue, std::less<>>;

inline constexpr std::string_view stage_blur_parameter = "compositing.blurRadius";

// The descriptor of a path that the writer may change, or null.
[[nodiscard]] const stage_node_registry::ParameterDescriptor*
stage_parameter_descriptor(std::string_view path,
                           stage_node_registry::ParameterWriter writer) noexcept;
[[nodiscard]] bool valid_stage_parameter(std::string_view path, const StageParameterValue& value,
                                         stage_node_registry::ParameterWriter writer) noexcept;
[[nodiscard]] bool valid_stage_parameters(const StageParameterOverride& patch,
                                          stage_node_registry::ParameterWriter writer) noexcept;
// Brings a blended sample back into its domain. A direction that cancels out keeps `fallback`.
[[nodiscard]] StageParameterValue constrain_stage_parameter(std::string_view path,
                                                            StageParameterValue value,
                                                            const StageParameterValue& fallback);
// Applies one additive delta, component by component.
[[nodiscard]] StageParameterValue add_stage_parameter(const StageParameterValue& base,
                                                      const StageParameterValue& delta) noexcept;
void merge_stage_parameters(StageParameterOverride& target, const StageParameterOverride& patch);

} // namespace noveltea::core

#endif // NOVELTEA_CORE_STAGE_PARAMETER_HPP
