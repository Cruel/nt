#include "noveltea/core/prepared_model.hpp"

#include <algorithm>

namespace noveltea::core {

std::optional<PreparedModelBounds> prepared_model_mesh_bounds(const PreparedModelMesh& mesh)
{
    std::optional<PreparedModelBounds> result;
    for (const auto& primitive : mesh.primitives) {
        for (const auto& vertex : primitive.vertices) {
            if (!result)
                result = PreparedModelBounds{vertex.position, vertex.position};
            for (std::size_t axis = 0; axis < vertex.position.size(); ++axis) {
                result->min[axis] = std::min(result->min[axis], vertex.position[axis]);
                result->max[axis] = std::max(result->max[axis], vertex.position[axis]);
            }
        }
    }
    return result;
}

} // namespace noveltea::core
