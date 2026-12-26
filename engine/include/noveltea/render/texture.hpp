#pragma once
#ifndef NOVELTEA_RENDER_TEXTURE_HPP
#define NOVELTEA_RENDER_TEXTURE_HPP

#include <cstdint>

namespace noveltea {

struct TextureId {
    uint16_t index = UINT16_MAX;

    [[nodiscard]] bool valid() const { return index != UINT16_MAX; }
};

} // namespace noveltea

#endif // NOVELTEA_RENDER_TEXTURE_HPP
