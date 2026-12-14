#pragma once

#include <nlohmann/json.hpp>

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
void prepare_native_shader_metadata(nlohmann::json& metadata, const nlohmann::json& project,
                                    const nlohmann::json& effective_materials,
                                    const nlohmann::json& revisions,
                                    const std::filesystem::path& pinned_root,
                                    const std::filesystem::path& cache_root,
                                    const std::filesystem::path& output_root,
                                    const std::vector<std::string>& variants,
                                    const std::function<bool()>& cancelled = {});

[[nodiscard]] nlohmann::json prepare_editor_models(const nlohmann::json& request);

// Session-private metadata for derived Model files. File bytes are owned by
// the bounded physical cache, not by this index or the authored Project.
struct WorkingRuntimeModelCache {
    struct Entry {
        std::string source_path;
        std::map<std::string, std::string> source_hashes;
        nlohmann::json files;
        nlohmann::json attribution;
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
};

// Physical preparation is deliberately separate from pure artifact assembly.
// The caller owns the admitted Project generation and must prove it remains
// current before and after this operation, including before publication.
[[nodiscard]] nlohmann::json
prepare_native_runtime_physical(const nlohmann::json& artifact, const nlohmann::json& admitted,
                                const std::string& project_root,
                                const std::function<bool()>& cancelled = {},
                                const WorkingRuntimePhysicalInputs* working = nullptr);

} // namespace noveltea::cli
