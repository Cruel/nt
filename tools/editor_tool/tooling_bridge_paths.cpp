#include "tooling_bridge_paths.hpp"

namespace noveltea::tooling_paths {

const char* system_asset_root() noexcept
{
#if defined(NOVELTEA_TOOLING_SYSTEM_ASSET_ROOT)
    return NOVELTEA_TOOLING_SYSTEM_ASSET_ROOT;
#else
    return "";
#endif
}

} // namespace noveltea::tooling_paths
