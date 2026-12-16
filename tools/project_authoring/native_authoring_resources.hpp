#pragma once

#include <jsoncons/json.hpp>

namespace noveltea::cli {
struct NativeMessageProjection;
}

namespace noveltea::cli {

// Partial, nonpublishable C++ authoring lowering. The result covers static
// Asset, Animation, and Script resource wire tables only. Gameplay programs,
// localization and Save Contracts must be provided by the complete compiler
// before this can become a prepared runtime artifact.
[[nodiscard]] jsoncons::json
lower_static_authoring_resources(const jsoncons::json& admitted_project);

// Lightweight gameplay identity/property slice. This is not a complete
// compiled Project and must never be passed to runtime cache publication.
[[nodiscard]] jsoncons::json
lower_static_authoring_identity(const jsoncons::json& admitted_project);

[[nodiscard]] jsoncons::json
lower_authoring_global_properties(const jsoncons::json& admitted_project,
                                  const NativeMessageProjection& messages);

} // namespace noveltea::cli
