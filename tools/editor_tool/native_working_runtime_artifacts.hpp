#pragma once

#include "native_authoring_messages.hpp"
#include "native_runtime_physical.hpp"
#include "tooling_native.hpp"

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
        const cli::NativeMessageWorkflowEvidence& message_workflow;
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
                                         const std::function<bool()>& cancelled, bool& reused);
    [[nodiscard]] bool release(const std::string& lease);
    [[nodiscard]] nlohmann::json run_test(const std::string& lease, const nlohmann::json& catalog,
                                          const nlohmann::json& test_id,
                                          const std::function<bool()>& cancelled,
                                          const RetainedTestProgress& progress) const;
    void discard_test_response() const noexcept;
    [[nodiscard]] static nlohmann::json blocked(std::string code, std::string message,
                                                std::string path = "/");

private:
    struct Content;
    struct Entry;
    void ensure_root();
    void evict();
    std::shared_ptr<Content> pin(std::string_view bytes, const std::string& expected);
    std::shared_ptr<Content> pin_verified(std::string_view bytes, const std::string& expected);
    std::shared_ptr<Content> retained_content(const std::string& expected) const;
    nlohmann::json acquire(const std::shared_ptr<Entry>& entry);

    std::filesystem::path root_;
    std::uint64_t sequence_ = 0;
    std::list<std::shared_ptr<Entry>> entries_;
    std::map<std::string, std::shared_ptr<Entry>> leases_;
    std::map<std::string, std::weak_ptr<Content>> content_;
    struct SourcePin {
        std::string revision;
        std::string sha256;
        std::weak_ptr<Content> content;
    };
    std::map<std::string, SourcePin> source_pins_;
    cli::WorkingRuntimeModelCache models_;
};

} // namespace noveltea::tooling
