#pragma once

#include "noveltea/render/material_parameter_value.hpp"

#include <bgfx/bgfx.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace noveltea::bgfx_backend {

inline constexpr const char* material_lut_sampler_name = "s_paramLut";

[[nodiscard]] constexpr bool is_material_lut_type(ShaderUniformType type) noexcept
{
    return type == ShaderUniformType::Curve || type == ShaderUniformType::Gradient;
}

// The role's conditional s_paramLut stage.
[[nodiscard]] std::optional<std::uint8_t> material_lut_stage(ShaderRole role) noexcept;

// Texel bytes for upload: RGBA16F, or normalized RGBA8 where half floats cannot be sampled.
[[nodiscard]] std::vector<std::uint8_t> encode_material_lut(const BakedMaterialLut& lut,
                                                            bool half_float);

struct MaterialLutTexture {
    MaterialLutTexture() = default;
    ~MaterialLutTexture();
    MaterialLutTexture(const MaterialLutTexture&) = delete;
    MaterialLutTexture& operator=(const MaterialLutTexture&) = delete;

    std::vector<ShaderUniformValue> values;
    // One packed uniform per value: (row V, minimum, maximum, active).
    std::vector<std::array<float, 4>> parameters;
    bgfx::TextureHandle texture = BGFX_INVALID_HANDLE;
};

// Occurrences with equal stops share one strip. Recorded frames keep theirs alive by reference.
class MaterialLutCache {
public:
    // Null only when the GPU texture cannot be created.
    [[nodiscard]] std::shared_ptr<const MaterialLutTexture>
    resolve(std::span<const ShaderUniformValue* const> values);
    void clear() { m_entries.clear(); }

private:
    // Most recently used last.
    std::vector<std::shared_ptr<const MaterialLutTexture>> m_entries;
};

} // namespace noveltea::bgfx_backend
