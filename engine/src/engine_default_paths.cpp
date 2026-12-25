#include "engine_default_paths.hpp"

namespace noveltea::engine_paths {

const char* default_runtime_asset_root() noexcept
{
#if defined(NOVELTEA_DEFAULT_RUNTIME_ASSET_ROOT)
    return NOVELTEA_DEFAULT_RUNTIME_ASSET_ROOT;
#else
    return "";
#endif
}

const char* default_project_asset_root() noexcept
{
#if defined(NOVELTEA_DEFAULT_PROJECT_ASSET_ROOT)
    return NOVELTEA_DEFAULT_PROJECT_ASSET_ROOT;
#elif defined(NOVELTEA_DEFAULT_RUNTIME_ASSET_ROOT)
    return NOVELTEA_DEFAULT_RUNTIME_ASSET_ROOT;
#else
    return "";
#endif
}

const char* default_cache_asset_root() noexcept
{
#if defined(NOVELTEA_DEFAULT_CACHE_ASSET_ROOT)
    return NOVELTEA_DEFAULT_CACHE_ASSET_ROOT;
#else
    return "";
#endif
}

} // namespace noveltea::engine_paths
