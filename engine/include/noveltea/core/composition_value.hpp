#pragma once
#ifndef NOVELTEA_CORE_COMPOSITION_VALUE_HPP
#define NOVELTEA_CORE_COMPOSITION_VALUE_HPP

#include "noveltea/core/domain_ids.hpp"
#include "noveltea/math/geometry.hpp"

#include <map>
#include <cstdint>
#include <string>
#include <variant>

namespace noveltea::core {

using CompositionValue = std::variant<bool, std::int64_t, double, std::string, Color, Vec2, Vec3,
                                      AssetId, AnimationId, MaterialId, MotionTrackId, TextStyleId>;
using CompositionInputs = std::map<std::string, CompositionValue>;

} // namespace noveltea::core

#endif // NOVELTEA_CORE_COMPOSITION_VALUE_HPP
