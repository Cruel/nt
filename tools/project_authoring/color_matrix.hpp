#pragma once

#include <cstddef>

namespace noveltea::authoring {
// Row-major 4x5 identity: ones on the diagonal, zero offsets.
// The validator and the compiler use different JSON types.
template<class Json> bool is_identity_color_matrix(const Json& matrix)
{
    if (!matrix.is_array() || matrix.size() != 20)
        return false;
    for (std::size_t i = 0; i < matrix.size(); ++i)
        if (!matrix.at(i).is_number() ||
            matrix.at(i).template as<double>() != (i % 6 == 0 ? 1.0 : 0.0))
            return false;
    return true;
}
} // namespace noveltea::authoring
