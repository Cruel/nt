#pragma once

#include <nlohmann/json.hpp>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <set>
#include <string>

namespace noveltea::tooling {

// Session-local physical preparation and immutable artifact leases. A consumer
// only receives a descriptor to native-owned files, never a gameplay object.
class WorkingRuntimeArtifacts {
public:
    WorkingRuntimeArtifacts();
    ~WorkingRuntimeArtifacts();
    WorkingRuntimeArtifacts(const WorkingRuntimeArtifacts&) = delete;
    WorkingRuntimeArtifacts& operator=(const WorkingRuntimeArtifacts&) = delete;

    struct Inputs {
        const std::filesystem::path& project_root;
        const nlohmann::json& project;
        const nlohmann::json& compiled;
        const nlohmann::json& effective_materials;
        const std::map<std::string, std::string>& revisions;
        const std::map<std::string, std::string>& overlays;
        const std::set<std::string>& deletions;
        const nlohmann::json& dependency_identity;
        const nlohmann::json& profile;
        std::string preview_locale;
        std::uint64_t watch_epoch;
    };

    [[nodiscard]] nlohmann::json prepare(const Inputs& inputs,
                                         const std::function<bool()>& cancelled,
                                         bool& reused);
    [[nodiscard]] bool release(const std::string& lease);
    [[nodiscard]] static nlohmann::json blocked(std::string code, std::string message,
                                                std::string path = "/");

private:
    struct Content;
    struct Entry;
    void ensure_root();
    void evict();
    std::shared_ptr<Content> pin(std::string_view bytes, const std::string& expected);
    nlohmann::json acquire(const std::shared_ptr<Entry>& entry);

    std::filesystem::path root_;
    std::uint64_t sequence_ = 0;
    std::list<std::shared_ptr<Entry>> entries_;
    std::map<std::string, std::shared_ptr<Entry>> leases_;
    std::map<std::string, std::weak_ptr<Content>> content_;
};

} // namespace noveltea::tooling
