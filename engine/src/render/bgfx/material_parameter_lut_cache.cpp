#include "render/bgfx/material_parameter_lut_cache.hpp"

#include "noveltea/render/material_contract.hpp"

#include <bx/math.h>

#include <algorithm>
#include <cstring>

namespace noveltea::bgfx_backend {

namespace {
constexpr std::size_t max_cached_strips = 128;
}

std::optional<std::uint8_t> material_lut_stage(ShaderRole role) noexcept
{
    const auto* contract = material_role_contract(to_string(role));
    return contract ? std::optional{contract->parameter_lut_stage} : std::nullopt;
}

std::vector<std::uint8_t> encode_material_lut(const BakedMaterialLut& lut, bool half_float)
{
    std::vector<std::uint8_t> bytes(lut.texels.size() * (half_float ? 2 : 1));
    for (std::size_t index = 0; index < lut.texels.size(); ++index) {
        if (half_float) {
            const std::uint16_t half = bx::halfFromFloat(lut.texels[index]);
            std::memcpy(bytes.data() + index * 2, &half, sizeof(half));
        } else {
            bytes[index] = static_cast<std::uint8_t>(lut.texels[index] * 255.0f + 0.5f);
        }
    }
    return bytes;
}

MaterialLutTexture::~MaterialLutTexture()
{
    if (bgfx::isValid(texture))
        bgfx::destroy(texture);
}

std::shared_ptr<const MaterialLutTexture>
MaterialLutCache::resolve(std::span<const ShaderUniformValue* const> values)
{
    const auto found = std::ranges::find_if(m_entries, [&](const auto& entry) {
        return std::ranges::equal(entry->values, values,
                                  [](const ShaderUniformValue& left,
                                     const ShaderUniformValue* right) { return left == *right; });
    });
    if (found != m_entries.end()) {
        std::rotate(found, found + 1, m_entries.end());
        return m_entries.back();
    }

    auto baked = bake_material_lut(values);
    const auto* caps = bgfx::getCaps();
    if (baked.rows == 0 || !caps)
        return nullptr;
    const bool half_float =
        (caps->formats[bgfx::TextureFormat::RGBA16F] & BGFX_CAPS_FORMAT_TEXTURE_2D) != 0;
    const auto pixels = encode_material_lut(baked, half_float);
    auto entry = std::make_shared<MaterialLutTexture>();
    entry->texture = bgfx::createTexture2D(
        material_lut_width, baked.rows, false, 1,
        half_float ? bgfx::TextureFormat::RGBA16F : bgfx::TextureFormat::RGBA8,
        BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP,
        bgfx::copy(pixels.data(), static_cast<std::uint32_t>(pixels.size())));
    if (!bgfx::isValid(entry->texture))
        return nullptr;
    entry->parameters = std::move(baked.parameters);
    for (const auto* value : values)
        entry->values.push_back(*value);
    if (m_entries.size() >= max_cached_strips)
        m_entries.erase(m_entries.begin());
    m_entries.push_back(entry);
    return entry;
}

} // namespace noveltea::bgfx_backend
