#pragma once
#ifndef NOVELTEA_RUNTIME_RUNNING_GAME_HPP
#define NOVELTEA_RUNTIME_RUNNING_GAME_HPP

#include "noveltea/core/compiled_package.hpp"
#include "noveltea/core/typed_save_slot_store.hpp"
#include "noveltea/runtime/runtime_session.hpp"

#include <memory>
#include <string>
#include <string_view>
#include <utility>

namespace noveltea::core {
struct ResetRuntimeInput;
struct RuntimeInputMessage;
} // namespace noveltea::core

namespace noveltea::runtime {

class ScriptCertificationPort;

class RuntimeSessionCandidate final {
public:
    RuntimeSessionCandidate(const RuntimeSessionCandidate&) = delete;
    RuntimeSessionCandidate& operator=(const RuntimeSessionCandidate&) = delete;
    RuntimeSessionCandidate(RuntimeSessionCandidate&&) = delete;
    RuntimeSessionCandidate& operator=(RuntimeSessionCandidate&&) = delete;
    ~RuntimeSessionCandidate();

    [[nodiscard]] const RuntimeDispatchResult& initial_result() const noexcept
    {
        return m_initial_result;
    }
    [[nodiscard]] const core::PersistableValue& startup_context() const noexcept
    {
        return m_startup_context;
    }
    [[nodiscard]] RuntimeDispatchResult take_initial_result() noexcept
    {
        return std::move(m_initial_result);
    }

private:
    friend class RunningGame;
    RuntimeSessionCandidate(ScriptInvocationPort* scripts, std::unique_ptr<RuntimeSession> session,
                            RuntimeDispatchResult initial_result,
                            core::PersistableValue startup_context,
                            core::TypedSaveSlotStore* saves = nullptr) noexcept;

    ScriptInvocationPort* m_scripts = nullptr;
    std::unique_ptr<RuntimeSession> m_session;
    RuntimeDispatchResult m_initial_result;
    core::PersistableValue m_startup_context{core::PersistableValue::Object{}};
    core::TypedSaveSlotStore* m_saves = nullptr;
};

class RunningGame final {
public:
    RunningGame() = delete;
    ~RunningGame();
    RunningGame(const RunningGame&) = delete;
    RunningGame& operator=(const RunningGame&) = delete;

    [[nodiscard]] static core::Result<std::unique_ptr<RunningGame>, core::Diagnostics>
    create(core::LoadedCompiledPackage package, ScriptCertificationPort& script_certifier,
           ScriptInvocationPort& scripts, PresentationModelPort& presentation_model,
           PresentationRuntimePort& presentation, core::TypedSaveSlotStore& saves,
           std::string runtime_locale = {},
           core::PersistableValue startup_context =
               core::PersistableValue{core::PersistableValue::Object{}},
           RuntimeProfileContext profile = {}, RuntimeBudgetConfiguration runtime_budget = {});

    [[nodiscard]] const core::LoadedCompiledPackage& package() const noexcept { return m_package; }
    [[nodiscard]] std::string_view runtime_locale() const noexcept { return m_runtime_locale; }
    [[nodiscard]] const core::PersistableValue& startup_context() const noexcept
    {
        return m_startup_context;
    }
    [[nodiscard]] core::Result<void, core::Diagnostics>
    install_prepared_video(core::PreparedVideo video);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    install_placeholder_video(core::PlaceholderVideo placeholder);
    [[nodiscard]] const std::vector<core::PlaceholderVideo>& placeholder_videos() const noexcept;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    install_locale_catalog(core::compiled::LocalizationCatalog catalog);
    void retain_locale_catalogs(std::string_view active_locale);
    [[nodiscard]] RuntimeDispatchResult commit_locale(std::string locale);
    [[nodiscard]] RuntimeDispatchResult reconcile_committed_locale_cues();
    void set_rollback_capture_enabled(bool enabled) noexcept
    {
        m_runtime_budget.capture_rollback = enabled;
        m_session->set_rollback_capture_enabled(enabled);
    }
    [[nodiscard]] RuntimeSession& session() noexcept { return *m_session; }
    [[nodiscard]] const RuntimeSession& session() const noexcept { return *m_session; }
    [[nodiscard]] core::Result<std::unique_ptr<RuntimeSessionCandidate>, core::Diagnostics>
    prepare_reset_candidate(const core::ResetRuntimeInput& reset, ScriptInvocationPort& scripts,
                            PresentationRuntimePort& presentation);
    [[nodiscard]] core::Result<std::unique_ptr<RuntimeSessionCandidate>, core::Diagnostics>
    prepare_load_candidate(core::TypedSaveSlotId slot, ScriptInvocationPort& scripts,
                           PresentationRuntimePort& presentation);
    [[nodiscard]] core::Result<std::unique_ptr<RuntimeSessionCandidate>, core::Diagnostics>
    prepare_rollback_candidate(const core::RuntimeInputMessage& input,
                               ScriptInvocationPort& scripts,
                               PresentationRuntimePort& presentation);
    [[nodiscard]] core::Result<std::unique_ptr<RuntimeSessionCandidate>, core::Diagnostics>
    prepare_profile_title_candidate(ScriptInvocationPort& scripts,
                                    PresentationRuntimePort& presentation,
                                    core::TypedSaveSlotStore& saves, RuntimeProfileContext profile,
                                    std::string locale);
    [[nodiscard]] std::unique_ptr<RuntimeSessionCandidate>
    commit_candidate(std::unique_ptr<RuntimeSessionCandidate> candidate) noexcept;

private:
    explicit RunningGame(core::LoadedCompiledPackage package) noexcept;
    [[nodiscard]] RuntimeSession::MotionDurationLookup motion_duration_lookup() const;
    [[nodiscard]] RuntimeSession::VideoDurationLookup video_duration_lookup() const;

    core::LoadedCompiledPackage m_package;
    ScriptInvocationPort* m_scripts = nullptr;
    std::unique_ptr<RuntimeSession> m_session;
    PresentationModelPort* m_presentation_model = nullptr;
    core::TypedSaveSlotStore* m_saves = nullptr;
    std::string m_runtime_locale;
    RuntimeBudgetConfiguration m_runtime_budget;
    core::PersistableValue m_startup_context{core::PersistableValue::Object{}};
};

} // namespace noveltea::runtime

#endif // NOVELTEA_RUNTIME_RUNNING_GAME_HPP
