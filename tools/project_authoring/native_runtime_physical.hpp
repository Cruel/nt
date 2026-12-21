#pragma once

#include <jsoncons/json.hpp>

#include <functional>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace noveltea::cli {

// Reuse the runtime shader compiler/reflection and revision checks without
// requiring a gameplay package. All project:/ inputs must be pinned under
// pinned_root; output_root and cache_root use the existing derived cache.
void prepare_native_shader_metadata(jsoncons::json& metadata, const jsoncons::json& project,
                                    const jsoncons::json& effective_materials,
                                    const jsoncons::json& revisions,
                                    const std::filesystem::path& pinned_root,
                                    const std::filesystem::path& cache_root,
                                    const std::filesystem::path& output_root,
                                    const std::vector<std::string>& variants,
                                    const std::function<bool()>& cancelled = {});

[[nodiscard]] jsoncons::json prepare_editor_models(const jsoncons::json& request);

// Session-private metadata for derived Model files. File bytes are owned by
// the bounded physical cache, not by this index or the authored Project.
struct WorkingRuntimeModelCache {
    struct Entry {
        std::string source_path;
        std::map<std::string, std::string> source_hashes;
        jsoncons::json files;
        jsoncons::json attribution;
    };
    std::map<std::string, Entry> entries;
};

// Working preparation must never publish into the saved CLI's build/cache
// namespace. The caller owns this private cache and the admitted source view.
struct WorkingRuntimePhysicalInputs {
    std::filesystem::path cache_root;
    const std::map<std::string, std::string>& overlays;
    const std::set<std::string>& deletions;
    // Optional consumer of the exact admitted bytes. It must cryptographically
    // identify and retain those immutable bytes until publication finishes.
    // With this consumer, ordinary package sources need one physical proof,
    // after derived preparation; the caller also owns the generation fence.
    std::function<std::string(const std::string&, const std::string&, std::string_view)>
        pin_source{};
    WorkingRuntimeModelCache* models = nullptr;
    // Content-addressed prepared video encodes are verified by source bytes and
    // effective encode recipe. Editor Play may share the Project's disposable
    // prepared-media cache while keeping all other working outputs isolated.
    bool share_verified_media_cache = false;
    // When true, Play uses the effective distribution recipe instead of the
    // local working preview ceiling.
    bool export_quality_video = false;
    // Editor Play "Wait when needed" startup: reuse cached videos and defer
    // unready clips until gameplay first demands them. Never set for exports.
    bool defer_unready_videos = false;
};

// Physical preparation is deliberately separate from pure artifact assembly.
// The caller owns the admitted Project generation and must prove it remains
// current before and after this operation, including before publication.
[[nodiscard]] jsoncons::json
prepare_native_runtime_physical(const jsoncons::json& artifact, const jsoncons::json& admitted,
                                const std::string& project_root,
                                const std::function<bool()>& cancelled = {},
                                const WorkingRuntimePhysicalInputs* working = nullptr);

} // namespace noveltea::cli
