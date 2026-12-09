#pragma once

#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/core/stage_controller_input.hpp"
#include "noveltea/runtime/runtime_capabilities.hpp"

#include <memory>
#include <string_view>

namespace noveltea::script {

using ControllerSamples = std::map<core::StageOccurrenceId, core::StageControllerSample>;

// Owned by the mounted controller; Lua handles retain this state rather than
// borrowing StageSnapshot node addresses. All borrowed data is callback-scoped.
class StageControllerContext final {
public:
    explicit StageControllerContext(core::StageOccurrenceId owner) : m_owner(owner) {}

    void begin(const core::StageSnapshot& snapshot, const core::StageEvaluationSamples& samples,
               std::shared_ptr<runtime::ControllerCommandBatch> batch) noexcept;
    void end() noexcept;
    void retire() noexcept;
    [[nodiscard]] core::StageOccurrenceId owner() const noexcept { return m_owner; }
    [[nodiscard]] const ControllerSamples& samples() const noexcept { return m_writes; }
    [[nodiscard]] const core::MountedStageNode* resolve(core::StageOccurrenceId id) const;
    [[nodiscard]] const core::MountedStageNode* node(std::string_view path) const;
    [[nodiscard]] std::optional<core::Transform> transform(core::StageOccurrenceId id) const;
    [[nodiscard]] std::optional<bool> visible(core::StageOccurrenceId id) const;
    [[nodiscard]] bool write(core::StageOccurrenceId id, const core::TransformOverride& value);
    [[nodiscard]] bool set_visible(core::StageOccurrenceId id, bool value);
    [[nodiscard]] bool set_region_admission(core::StageOccurrenceId id, std::string_view region,
                                            bool value);
    [[nodiscard]] bool commit_transform(core::StageOccurrenceId id);
    void clear_input() noexcept;
    [[nodiscard]] bool set_key(core::StageControllerKey key, bool down);
    void set_pointer(std::optional<Vec2> pointer) noexcept { m_pointer = pointer; }
    [[nodiscard]] bool is_down(core::StageControllerKey key) const noexcept;
    [[nodiscard]] std::optional<Vec2> pointer() const noexcept;

private:
    core::StageOccurrenceId m_owner;
    const core::StageSnapshot* m_snapshot = nullptr;
    const core::StageEvaluationSamples* m_base_samples = nullptr;
    std::shared_ptr<runtime::ControllerCommandBatch> m_batch;
    ControllerSamples m_writes;
    std::set<core::StageControllerKey> m_held;
    std::optional<Vec2> m_pointer;
};

void merge_controller_samples(ControllerSamples& target, const ControllerSamples& source);

} // namespace noveltea::script
