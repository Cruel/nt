#include "noveltea/assets/mandatory_asset_gate.hpp"
#include "../model_phase_update.hpp"
#include "noveltea/runtime/flow_prediction.hpp"

#include "noveltea/assets/asset_cache_keys.hpp"
#include "noveltea/assets/asset_manager.hpp"
#include "noveltea/assets/prepared_video_texture.hpp"
#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/core/stage_motion.hpp"
#include "noveltea/presentation/presentation_operation_requests.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <limits>
#include <sstream>
#include <set>
#include <type_traits>
#include <utility>

namespace noveltea::assets {
namespace {

using StructuredAssetRequestHandle =
    std::variant<AssetRequestHandle<FontAsset>, AssetRequestHandle<TextureAsset>,
                 AssetRequestHandle<HotspotMaskAsset>, AssetRequestHandle<ShaderProgramAsset>,
                 AssetRequestHandle<MaterialAsset>, AssetRequestHandle<AudioAsset>,
                 AssetRequestHandle<ModelAsset>>;

struct PendingRecord {
    StructuredAssetRequestDescriptor descriptor;
    StructuredAssetRequestHandle handle;
};

std::atomic<std::uint64_t> s_next_loading_operation{1};

core::LoadingOperationId allocate_loading_operation() noexcept
{
    const auto value = s_next_loading_operation.fetch_add(1, std::memory_order_relaxed);
    if (value == 0 || value == std::numeric_limits<std::uint64_t>::max()) {
        s_next_loading_operation.store(2, std::memory_order_relaxed);
        return {1};
    }
    return {value};
}

core::Diagnostic group_diagnostic(std::string code, std::string message)
{
    return {.code = std::move(code), .message = std::move(message)};
}

std::string_view publication_diagnostic_code(AssetLeaseLookupScope scope) noexcept
{
    return scope == AssetLeaseLookupScope::Runtime
               ? std::string_view{"assets.mandatory_publication.runtime"}
               : std::string_view{"assets.mandatory_publication.focused_preview"};
}

std::string logical_project_path(std::string_view path)
{
    if (path.starts_with("project:/") || path.starts_with("system:/"))
        return std::string(path);
    return "project:/" + std::string(path);
}

#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
core::AssetProfilerPredictionRoot prediction_root(runtime::FlowPredictionRootKind kind) noexcept
{
    switch (kind) {
    case runtime::FlowPredictionRootKind::FlowExecution:
        return core::AssetProfilerPredictionRoot::FlowExecution;
    case runtime::FlowPredictionRootKind::DetachedFlowExecution:
        return core::AssetProfilerPredictionRoot::DetachedFlowExecution;
    case runtime::FlowPredictionRootKind::ProspectiveRoomEntry:
        return core::AssetProfilerPredictionRoot::ProspectiveRoomEntry;
    case runtime::FlowPredictionRootKind::ResidentRoomContext:
        return core::AssetProfilerPredictionRoot::ResidentRoomContext;
    }
    return core::AssetProfilerPredictionRoot::FlowExecution;
}

std::string prediction_point_name(const core::compiled::FlowPredictionPoint& point)
{
    return std::visit(
        [](const auto& value) -> std::string {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, core::compiled::SceneEntryPredictionPoint>) {
                return "scene:" + value.scene.text() + ":entry";
            } else if constexpr (std::is_same_v<T, core::compiled::SceneStepPredictionPoint>) {
                return "scene:" + value.scene.text() + ":step:" + value.step.text();
            } else if constexpr (std::is_same_v<T, core::compiled::SceneTerminalPredictionPoint>) {
                return "scene:" + value.scene.text() + ":terminal";
            } else if constexpr (std::is_same_v<T, core::compiled::DialogueEntryPredictionPoint>) {
                return "dialogue:" + value.dialogue.text() + ":entry";
            } else if constexpr (std::is_same_v<T,
                                                core::compiled::DialoguePositionPredictionPoint>) {
                std::string_view stage = "enter-block";
                switch (value.stage) {
                case core::compiled::DialoguePredictionStage::EnterBlock:
                    break;
                case core::compiled::DialoguePredictionStage::PresentSegment:
                    stage = "present-segment";
                    break;
                case core::compiled::DialoguePredictionStage::ApplySegmentEffects:
                    stage = "apply-segment-effects";
                    break;
                case core::compiled::DialoguePredictionStage::PresentChoices:
                    stage = "present-choices";
                    break;
                case core::compiled::DialoguePredictionStage::ApplyChoiceEffects:
                    stage = "apply-choice-effects";
                    break;
                case core::compiled::DialoguePredictionStage::FollowEdge:
                    stage = "follow-edge";
                    break;
                }
                auto result = "dialogue:" + value.dialogue.text() + ":block:" + value.block.text() +
                              ":" + std::string(stage) + ":cursor:" + std::to_string(value.cursor);
                if (value.segment)
                    result += ":segment:" + value.segment->text();
                if (value.edge)
                    result += ":edge:" + value.edge->text();
                return result;
            } else if constexpr (std::is_same_v<T,
                                                core::compiled::DialogueTerminalPredictionPoint>) {
                return "dialogue:" + value.dialogue.text() + ":terminal";
            } else if constexpr (std::is_same_v<T, core::compiled::RoomLifecyclePredictionPoint>) {
                std::string_view stage = "presentation";
                switch (value.stage) {
                case core::compiled::RoomLifecyclePredictionStage::BeforeLeave:
                    stage = "before-leave";
                    break;
                case core::compiled::RoomLifecyclePredictionStage::BeforeEnter:
                    stage = "before-enter";
                    break;
                case core::compiled::RoomLifecyclePredictionStage::Presentation:
                    break;
                case core::compiled::RoomLifecyclePredictionStage::AfterLeave:
                    stage = "after-leave";
                    break;
                case core::compiled::RoomLifecyclePredictionStage::AfterEnter:
                    stage = "after-enter";
                    break;
                }
                return "room:" + value.room.text() + ":" + std::string(stage);
            } else if constexpr (std::is_same_v<T,
                                                core::compiled::InteractionRulePredictionPoint>) {
                return "interaction:" + value.interaction.text() + ":rule:" + value.rule.text();
            } else if constexpr (std::is_same_v<T, core::compiled::VerbDefaultPredictionPoint>) {
                return "verb:" + value.verb.text() + ":default";
            } else if constexpr (std::is_same_v<T, core::compiled::ResidentLayoutPredictionPoint>) {
                return "layout:" + value.layout.text() + ":resident";
            } else {
                return "interaction:undefined";
            }
        },
        point);
}
#endif

AudioClipKind audio_kind(core::compiled::AudioPurpose channel) noexcept
{
    switch (channel) {
    case core::compiled::AudioPurpose::SoundEffect:
        return AudioClipKind::Sfx;
    case core::compiled::AudioPurpose::Music:
        return AudioClipKind::Music;
    case core::compiled::AudioPurpose::Voice:
        return AudioClipKind::Voice;
    case core::compiled::AudioPurpose::Ambience:
        return AudioClipKind::Ambience;
    case core::compiled::AudioPurpose::UiSound:
        return AudioClipKind::Sfx;
    }
    return AudioClipKind::Auto;
}

bool same_scene_prediction_root(const runtime::ActiveScenePredictionRoot& left,
                                const runtime::ActiveScenePredictionRoot& right) noexcept
{
    return left == right;
}

bool same_dialogue_prediction_root(const runtime::ActiveDialoguePredictionRoot& left,
                                   const runtime::ActiveDialoguePredictionRoot& right) noexcept
{
    return left == right;
}

bool same_prediction_context(const runtime::FlowPredictionContext& left,
                             const runtime::FlowPredictionContext& right) noexcept
{
    if (left.current_room != right.current_room ||
        left.global_properties != right.global_properties ||
        left.condition_facts != right.condition_facts ||
        left.prospective_room_entries != right.prospective_room_entries ||
        left.active_interaction != right.active_interaction ||
        left.active_room_transition != right.active_room_transition ||
        left.suspended_scenes.size() != right.suspended_scenes.size() ||
        left.suspended_dialogues.size() != right.suspended_dialogues.size() ||
        left.suspended_interactions != right.suspended_interactions ||
        left.suspended_room_transitions != right.suspended_room_transitions ||
        left.detached_scenes.size() != right.detached_scenes.size() ||
        left.detached_dialogues.size() != right.detached_dialogues.size() ||
        left.detached_suspended_scenes.size() != right.detached_suspended_scenes.size() ||
        left.detached_suspended_dialogues.size() != right.detached_suspended_dialogues.size())
        return false;
    for (std::size_t index = 0; index < left.suspended_scenes.size(); ++index) {
        if (!same_scene_prediction_root(left.suspended_scenes[index],
                                        right.suspended_scenes[index]))
            return false;
    }
    for (std::size_t index = 0; index < left.suspended_dialogues.size(); ++index) {
        if (!same_dialogue_prediction_root(left.suspended_dialogues[index],
                                           right.suspended_dialogues[index]))
            return false;
    }
    for (std::size_t index = 0; index < left.detached_scenes.size(); ++index) {
        if (!same_scene_prediction_root(left.detached_scenes[index], right.detached_scenes[index]))
            return false;
    }
    for (std::size_t index = 0; index < left.detached_dialogues.size(); ++index) {
        if (!same_dialogue_prediction_root(left.detached_dialogues[index],
                                           right.detached_dialogues[index]))
            return false;
    }
    for (std::size_t index = 0; index < left.detached_suspended_scenes.size(); ++index) {
        if (!same_scene_prediction_root(left.detached_suspended_scenes[index],
                                        right.detached_suspended_scenes[index]))
            return false;
    }
    for (std::size_t index = 0; index < left.detached_suspended_dialogues.size(); ++index) {
        if (!same_dialogue_prediction_root(left.detached_suspended_dialogues[index],
                                           right.detached_suspended_dialogues[index]))
            return false;
    }
    return true;
}

template<class T>
const AssetLease<T>* find_lease(const std::vector<StructuredAssetLeaseRecord>& records,
                                const AssetCacheKey& key) noexcept
{
    for (const auto& record : records) {
        const auto* lease = std::get_if<AssetLease<T>>(&record.lease);
        if (lease != nullptr && lease->cache_key() == key)
            return lease;
    }
    return nullptr;
}

template<class T>
const AssetLease<T>* find_lease_by_identity(const std::vector<StructuredAssetLeaseRecord>& records,
                                            std::string_view stable_identity) noexcept
{
    for (const auto& record : records) {
        const auto* lease = std::get_if<AssetLease<T>>(&record.lease);
        if (lease != nullptr && lease->cache_key().stable_identity == stable_identity)
            return lease;
    }
    return nullptr;
}

core::Result<StructuredAssetRequestHandle, core::Diagnostic>
submit_request(AssetManager& assets, const StructuredAssetRequestDescriptor& descriptor,
               AssetRequestReason reason) noexcept
{
    const auto wrap =
        [](auto result) -> core::Result<StructuredAssetRequestHandle, core::Diagnostic> {
        if (!result) {
            return core::Result<StructuredAssetRequestHandle, core::Diagnostic>::failure(
                std::move(result).error());
        }
        return core::Result<StructuredAssetRequestHandle, core::Diagnostic>::success(
            StructuredAssetRequestHandle{std::move(*result.value_if())});
    };
    return std::visit(
        [&](const auto& request) -> core::Result<StructuredAssetRequestHandle, core::Diagnostic> {
            using T = std::decay_t<decltype(request)>;
            if constexpr (std::is_same_v<T, FontAssetRequest>)
                return wrap(assets.request_font(request, reason));
            else if constexpr (std::is_same_v<T, TextureAssetRequest>)
                return wrap(assets.request_texture(request, reason));
            else if constexpr (std::is_same_v<T, ModelAssetRequest>)
                return wrap(assets.request_model(request, reason));
            else if constexpr (std::is_same_v<T, HotspotMaskAssetRequest>)
                return wrap(assets.request_hotspot_mask(request, reason));
            else if constexpr (std::is_same_v<T, ShaderProgramAssetRequest>)
                return wrap(assets.request_shader_program(request, reason));
            else if constexpr (std::is_same_v<T, MaterialAssetRequest>)
                return wrap(assets.request_material(request, reason));
            else
                return wrap(assets.request_audio(request, reason));
        },
        descriptor.request);
}

AssetRequestState request_state(const StructuredAssetRequestHandle& handle) noexcept
{
    return std::visit([](const auto& value) { return value.state(); }, handle);
}

core::Diagnostics request_diagnostics(const StructuredAssetRequestHandle& handle)
{
    return std::visit([](const auto& value) { return value.diagnostics(); }, handle);
}

AssetRequestId request_id(const StructuredAssetRequestHandle& handle) noexcept
{
    return std::visit([](const auto& value) { return value.id(); }, handle);
}

void cancel_request(StructuredAssetRequestHandle& handle) noexcept
{
    std::visit([](auto& value) { value.cancel(); }, handle);
}

std::optional<StructuredAssetLease>
take_ready_request(StructuredAssetRequestHandle&& handle) noexcept
{
    return std::visit(
        [](auto&& value) -> std::optional<StructuredAssetLease> {
            auto lease = std::move(value).take_ready();
            if (!lease)
                return std::nullopt;
            return StructuredAssetLease{std::move(*lease)};
        },
        std::move(handle));
}

MandatoryAssetGateResult gate_result(const MandatoryAssetRequestGroup* group)
{
    if (group == nullptr)
        return {};
    switch (group->state_on_owner()) {
    case MandatoryAssetGroupState::Pending:
        return {.disposition = MandatoryAssetGateDisposition::Pending, .diagnostics = {}};
    case MandatoryAssetGroupState::Ready:
        return {.disposition = MandatoryAssetGateDisposition::Ready, .diagnostics = {}};
    case MandatoryAssetGroupState::Failed:
        return {.disposition = MandatoryAssetGateDisposition::Failed,
                .diagnostics = group->progress_on_owner().diagnostics};
    case MandatoryAssetGroupState::Canceled:
        return {.disposition = MandatoryAssetGateDisposition::Canceled,
                .diagnostics = group->progress_on_owner().diagnostics};
    }
    return {};
}

} // namespace

StructuredAssetLeaseSet::StructuredAssetLeaseSet(
    std::vector<StructuredAssetLeaseRecord> records) noexcept
    : m_records(std::move(records))
{
}

std::size_t StructuredAssetLeaseSet::size() const noexcept { return m_records.size(); }
bool StructuredAssetLeaseSet::empty() const noexcept { return m_records.empty(); }

bool StructuredAssetLeaseSet::contains(const AssetCacheKey& key) const noexcept
{
    return std::ranges::any_of(
        m_records, [&](const auto& record) { return record.descriptor.cache_key == key; });
}

const AssetLease<FontAsset>*
StructuredAssetLeaseSet::find_font(const AssetCacheKey& key) const noexcept
{
    return find_lease<FontAsset>(m_records, key);
}

const AssetLease<FontAsset>*
StructuredAssetLeaseSet::find_font_by_identity(std::string_view stable_identity) const noexcept
{
    return find_lease_by_identity<FontAsset>(m_records, stable_identity);
}

const AssetLease<TextureAsset>*
StructuredAssetLeaseSet::find_texture(const AssetCacheKey& key) const noexcept
{
    return find_lease<TextureAsset>(m_records, key);
}

const AssetLease<TextureAsset>*
StructuredAssetLeaseSet::find_texture_by_identity(std::string_view stable_identity) const noexcept
{
    return find_lease_by_identity<TextureAsset>(m_records, stable_identity);
}

const AssetLease<ModelAsset>*
StructuredAssetLeaseSet::find_model(const AssetCacheKey& key) const noexcept
{
    return find_lease<ModelAsset>(m_records, key);
}

const AssetLease<ModelAsset>*
StructuredAssetLeaseSet::find_model_by_identity(std::string_view stable_identity) const noexcept
{
    return find_lease_by_identity<ModelAsset>(m_records, stable_identity);
}

const AssetLease<HotspotMaskAsset>*
StructuredAssetLeaseSet::find_hotspot_mask(const AssetCacheKey& key) const noexcept
{
    return find_lease<HotspotMaskAsset>(m_records, key);
}

const AssetLease<HotspotMaskAsset>* StructuredAssetLeaseSet::find_hotspot_mask_by_identity(
    std::string_view stable_identity) const noexcept
{
    return find_lease_by_identity<HotspotMaskAsset>(m_records, stable_identity);
}

const AssetLease<ShaderProgramAsset>*
StructuredAssetLeaseSet::find_shader_program(const AssetCacheKey& key) const noexcept
{
    return find_lease<ShaderProgramAsset>(m_records, key);
}

const AssetLease<ShaderProgramAsset>* StructuredAssetLeaseSet::find_shader_program_by_identity(
    std::string_view stable_identity) const noexcept
{
    return find_lease_by_identity<ShaderProgramAsset>(m_records, stable_identity);
}

const AssetLease<MaterialAsset>*
StructuredAssetLeaseSet::find_material(const AssetCacheKey& key) const noexcept
{
    return find_lease<MaterialAsset>(m_records, key);
}

const AssetLease<MaterialAsset>*
StructuredAssetLeaseSet::find_material_by_identity(std::string_view stable_identity) const noexcept
{
    return find_lease_by_identity<MaterialAsset>(m_records, stable_identity);
}

const AssetLease<AudioAsset>*
StructuredAssetLeaseSet::find_audio(const AssetCacheKey& key) const noexcept
{
    return find_lease<AudioAsset>(m_records, key);
}

const AssetLease<AudioAsset>*
StructuredAssetLeaseSet::find_audio_by_identity(std::string_view stable_identity) const noexcept
{
    return find_lease_by_identity<AudioAsset>(m_records, stable_identity);
}

std::string StructuredAssetLeaseSet::describe_texture_keys() const
{
    std::ostringstream output;
    bool first = true;
    for (const auto& record : m_records) {
        const auto* lease = std::get_if<AssetLease<TextureAsset>>(&record.lease);
        if (lease == nullptr)
            continue;
        if (!first)
            output << ", ";
        first = false;
        const auto& key = lease->cache_key();
        output << key.stable_identity << "@" << key.source_generation.value;
    }
    return first ? "<none>" : output.str();
}

struct MandatoryAssetRequestGroup::Impl {
    Impl(AssetManager& manager, std::vector<StructuredAssetRequestDescriptor> descriptors,
         MandatoryAssetGroupOptions configured_options, Clock::time_point start) noexcept
        : assets(manager), requests(std::move(descriptors)), options(configured_options),
          started_at(start)
    {
        begin_on_owner(start);
    }

    ~Impl() { close_wait(Clock::now(), core::AssetWaitResult::Canceled); }

    void begin_on_owner(Clock::time_point now) noexcept
    {
        pending.clear();
        ready_leases.reset();
        state = MandatoryAssetGroupState::Pending;
        started_at = now;
        immediate_overlay = options.show_overlay_immediately;
        progress = {.operation = allocate_loading_operation(),
                    .phase = options.phase,
                    .state = core::LoadingState::Active,
                    .completed_units = 0,
                    .total_units = requests.size(),
                    .retryable = false,
                    .diagnostics = {}};

        for (const auto& descriptor : requests) {
            auto submitted = submit_request(assets, descriptor, options.reason);
            if (!submitted) {
                progress.diagnostics.push_back(std::move(submitted).error());
                fail_on_owner();
                return;
            }
            pending.push_back({descriptor, std::move(*submitted.value_if())});
        }
        if (pending.empty()) {
            state = MandatoryAssetGroupState::Ready;
            progress.state = core::LoadingState::Completed;
            progress.retryable = false;
            ready_leases.emplace();
        }
        wait_open = false;
    }

    void open_wait_after_initial_poll(Clock::time_point now) noexcept
    {
        if (wait_open || state != MandatoryAssetGroupState::Pending)
            return;
        initial_waiting.clear();
        for (const auto& record : pending) {
            if (request_state(record.handle) != AssetRequestState::Ready) {
                initial_waiting.push_back({.cache_key = record.descriptor.cache_key,
                                           .request_id = request_id(record.handle)});
            }
        }
        if (initial_waiting.empty())
            return;
        wait_open = true;
#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
        if (auto* sink = assets.asset_profiler_sink_on_owner()) {
            sink->record_asset_wait_started({.operation = progress.operation,
                                             .phase = progress.phase,
                                             .presentation_revision = options.presentation_revision,
                                             .started_at = started_at,
                                             .waiting_requests = initial_waiting});
        }
#endif
        (void)now;
    }

    void close_wait(Clock::time_point now, core::AssetWaitResult result) noexcept
    {
        if (!wait_open)
            return;
#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
        if (auto* sink = assets.asset_profiler_sink_on_owner()) {
            sink->record_asset_wait_finished({.operation = progress.operation,
                                              .finished_at = now,
                                              .result = result,
                                              .diagnostics = progress.diagnostics});
        }
#endif
        wait_open = false;
        initial_waiting.clear();
    }

    void fail_on_owner() noexcept
    {
        for (auto& record : pending)
            cancel_request(record.handle);
        pending.clear();
        retained.clear();
        state = MandatoryAssetGroupState::Failed;
        progress.state = core::LoadingState::Failed;
        progress.retryable = false;
        if (progress.diagnostics.empty()) {
            progress.diagnostics.push_back(group_diagnostic("assets.mandatory_group_failed",
                                                            "Mandatory asset preparation failed"));
        }
    }

    AssetManager& assets;
    std::vector<StructuredAssetRequestDescriptor> requests;
    MandatoryAssetGroupOptions options;
    Clock::time_point started_at;
    std::vector<PendingRecord> pending;
    std::vector<StructuredAssetLeaseRecord> retained;
    std::optional<StructuredAssetLeaseSet> ready_leases;
    core::LoadingProgress progress;
    MandatoryAssetGroupState state = MandatoryAssetGroupState::Pending;
    bool immediate_overlay = false;
    bool leases_taken = false;
    bool wait_open = false;
    std::vector<core::AssetWaitParticipant> initial_waiting;
};

MandatoryAssetRequestGroup::MandatoryAssetRequestGroup(
    AssetManager& assets, std::vector<StructuredAssetRequestDescriptor> requests,
    MandatoryAssetGroupOptions options, Clock::time_point started_at) noexcept
    : m_impl(std::make_unique<Impl>(assets, std::move(requests), options, started_at))
{
}

MandatoryAssetRequestGroup::~MandatoryAssetRequestGroup() { cancel_on_owner(); }
MandatoryAssetRequestGroup::MandatoryAssetRequestGroup(MandatoryAssetRequestGroup&&) noexcept =
    default;
MandatoryAssetRequestGroup&
MandatoryAssetRequestGroup::operator=(MandatoryAssetRequestGroup&& other) noexcept
{
    if (this == &other)
        return *this;
    cancel_on_owner();
    m_impl = std::move(other.m_impl);
    return *this;
}

void MandatoryAssetRequestGroup::poll_on_owner(Clock::time_point now) noexcept
{
    if (m_impl == nullptr || m_impl->state != MandatoryAssetGroupState::Pending)
        return;

    std::size_t ready_count = 0;
    for (const auto& record : m_impl->pending) {
        const auto state = request_state(record.handle);
        if (state == AssetRequestState::Ready) {
            ++ready_count;
            continue;
        }
        if (state == AssetRequestState::Failed || state == AssetRequestState::Canceled) {
            auto diagnostics = request_diagnostics(record.handle);
            if (diagnostics.empty()) {
                diagnostics.push_back(group_diagnostic(
                    state == AssetRequestState::Canceled ? "assets.mandatory_request_canceled"
                                                         : "assets.mandatory_request_failed",
                    "A mandatory typed asset request reached a terminal state"));
            }
            core::append_diagnostics(m_impl->progress.diagnostics, std::move(diagnostics));
            m_impl->progress.completed_units = m_impl->retained.size() + ready_count;
            m_impl->fail_on_owner();
            m_impl->close_wait(now, core::AssetWaitResult::Failed);
            return;
        }
    }

    m_impl->progress.completed_units = m_impl->retained.size() + ready_count;
    if (ready_count != m_impl->pending.size()) {
        m_impl->open_wait_after_initial_poll(now);
        return;
    }

    std::vector<StructuredAssetLeaseRecord> leases;
    leases.reserve(m_impl->pending.size());
    for (auto& record : m_impl->pending) {
        auto lease = take_ready_request(std::move(record.handle));
        if (!lease) {
            m_impl->progress.diagnostics.push_back(group_diagnostic(
                "assets.mandatory_ready_lease_missing",
                "A Ready mandatory request could not transfer its reservation pin to a lease"));
            m_impl->fail_on_owner();
            m_impl->close_wait(now, core::AssetWaitResult::Failed);
            return;
        }
        leases.push_back({std::move(record.descriptor), std::move(*lease)});
    }
    m_impl->pending.clear();
    // Geometry is the authority for material sampling. Keep the first wave pinned
    // until every selected texture is resident under the same transaction.
    std::set<std::string> seen;
    for (const auto& record : leases) {
        const auto* model = std::get_if<AssetLease<ModelAsset>>(&record.lease);
        if (!model)
            continue;
        for (const auto& demand : record.descriptor.model_demands) {
            auto textures = model_texture_requests(model->asset(), demand);
            if (!textures) {
                m_impl->progress.diagnostics.push_back(textures.error());
                m_impl->fail_on_owner();
                m_impl->close_wait(now, core::AssetWaitResult::Failed);
                return;
            }
            auto variants =
                model_override_texture_requests(model->asset(), demand, textures.value());
            for (auto& [slot, request] : textures.value()) {
                (void)slot;
                variants.push_back(std::move(request));
            }
            for (auto& request : variants) {
                auto key =
                    make_texture_cache_key(request, record.descriptor.cache_key.source_generation);
                if (!seen.insert(key.stable_identity).second)
                    continue;
                StructuredAssetRequestDescriptor descriptor{std::move(request), std::move(key)};
                auto submitted = submit_request(m_impl->assets, descriptor, m_impl->options.reason);
                if (!submitted) {
                    m_impl->progress.diagnostics.push_back(std::move(submitted).error());
                    m_impl->fail_on_owner();
                    m_impl->close_wait(now, core::AssetWaitResult::Failed);
                    return;
                }
                m_impl->pending.push_back(
                    {std::move(descriptor), std::move(*submitted.value_if())});
            }
        }
    }
    if (!m_impl->pending.empty()) {
        m_impl->retained = std::move(leases);
        m_impl->progress.total_units = m_impl->retained.size() + m_impl->pending.size();
        m_impl->open_wait_after_initial_poll(now);
        // Texture requests can already be Ready from the committed frame.
        // Finish that wave now instead of introducing a spurious admission
        // barrier on every animated Model snapshot. Only model requests can
        // expand into texture demands, so this second poll is bounded.
        if (std::ranges::all_of(m_impl->pending, [](const auto& record) {
                return request_state(record.handle) == AssetRequestState::Ready;
            }))
            poll_on_owner(now);
        return;
    }
    for (auto& record : m_impl->retained)
        leases.push_back(std::move(record));
    m_impl->retained.clear();
    m_impl->ready_leases.emplace(std::move(leases));
    m_impl->state = MandatoryAssetGroupState::Ready;
    m_impl->progress.completed_units = m_impl->progress.total_units.value_or(0);
    m_impl->progress.state = core::LoadingState::Completed;
    m_impl->progress.retryable = false;
    m_impl->close_wait(now, core::AssetWaitResult::Completed);
}

void MandatoryAssetRequestGroup::cancel_on_owner() noexcept
{
    if (m_impl == nullptr || m_impl->state == MandatoryAssetGroupState::Canceled)
        return;
    for (auto& record : m_impl->pending)
        cancel_request(record.handle);
    m_impl->pending.clear();
    m_impl->retained.clear();
    m_impl->ready_leases.reset();
    m_impl->state = MandatoryAssetGroupState::Canceled;
    m_impl->progress.state = core::LoadingState::Canceled;
    m_impl->progress.retryable = false;
    m_impl->close_wait(Clock::now(), core::AssetWaitResult::Canceled);
}

void MandatoryAssetRequestGroup::show_overlay_immediately_on_owner() noexcept
{
    if (m_impl != nullptr)
        m_impl->immediate_overlay = true;
}

MandatoryAssetGroupState MandatoryAssetRequestGroup::state_on_owner() const noexcept
{
    return m_impl == nullptr ? MandatoryAssetGroupState::Canceled : m_impl->state;
}

const core::LoadingProgress& MandatoryAssetRequestGroup::progress_on_owner() const noexcept
{
    static const core::LoadingProgress empty{};
    return m_impl == nullptr ? empty : m_impl->progress;
}

bool MandatoryAssetRequestGroup::overlay_visible_on_owner(Clock::time_point now) const noexcept
{
    if (m_impl == nullptr || m_impl->state == MandatoryAssetGroupState::Ready ||
        m_impl->state == MandatoryAssetGroupState::Canceled)
        return false;
    if (m_impl->state == MandatoryAssetGroupState::Failed || m_impl->immediate_overlay)
        return true;
    return now - m_impl->started_at >= m_impl->options.overlay_grace;
}

std::optional<StructuredAssetLeaseSet>
MandatoryAssetRequestGroup::take_ready_leases_on_owner() noexcept
{
    if (m_impl == nullptr || m_impl->state != MandatoryAssetGroupState::Ready ||
        m_impl->leases_taken || !m_impl->ready_leases)
        return std::nullopt;
    m_impl->leases_taken = true;
    return std::move(m_impl->ready_leases);
}

MandatoryPublicationTransaction::MandatoryPublicationTransaction(
    MandatoryPublicationScope& scope, AssetSourceGeneration source_generation) noexcept
    : m_scope(&scope), m_source_generation(source_generation)
{
}

MandatoryPublicationTransaction::~MandatoryPublicationTransaction() { rollback_on_owner(); }

MandatoryPublicationTransaction::MandatoryPublicationTransaction(
    MandatoryPublicationTransaction&& other) noexcept
    : m_scope(std::exchange(other.m_scope, nullptr)), m_source_generation(other.m_source_generation)
{
}

MandatoryPublicationTransaction&
MandatoryPublicationTransaction::operator=(MandatoryPublicationTransaction&& other) noexcept
{
    if (this == &other)
        return *this;
    rollback_on_owner();
    m_scope = std::exchange(other.m_scope, nullptr);
    m_source_generation = other.m_source_generation;
    return *this;
}

core::DiagnosticResult<void>
MandatoryPublicationTransaction::commit_on_owner(bool retain_predecessor) noexcept
{
    if (m_scope == nullptr) {
        return core::DiagnosticResult<void>::failure(
            {.code = "assets.mandatory_publication_transaction_inactive",
             .message = "Mandatory publication transaction is no longer active"});
    }
    auto committed = m_scope->commit_candidate_on_owner(m_source_generation, retain_predecessor);
    if (committed)
        m_scope = nullptr;
    return committed;
}

void MandatoryPublicationTransaction::rollback_on_owner() noexcept
{
    if (m_scope == nullptr)
        return;
    m_scope->rollback_candidate_on_owner();
    m_scope = nullptr;
}

bool MandatoryPublicationTransaction::active_on_owner() const noexcept
{
    return m_scope != nullptr;
}

MandatoryPublicationScope::MandatoryPublicationScope(AssetManager& assets,
                                                     AssetLeaseLookupScope kind) noexcept
    : m_assets(assets), m_kind(kind)
{
}

MandatoryPublicationScope::~MandatoryPublicationScope() { clear_on_owner(); }

MandatoryPublicationTransaction MandatoryPublicationScope::begin_transaction_on_owner(
    StructuredAssetLeaseSet leases, AssetSourceGeneration source_generation) noexcept
{
    rollback_candidate_on_owner();
    m_assets.stage_candidate_leases_on_owner(m_kind, std::move(leases));
    m_candidate_active = true;
    m_assets.record_lifecycle_telemetry_on_owner(
        core::AssetTelemetryEventKind::MandatoryCandidateStaged,
        publication_diagnostic_code(m_kind));
    return MandatoryPublicationTransaction(*this, source_generation);
}

core::DiagnosticResult<void>
MandatoryPublicationScope::commit_candidate_on_owner(AssetSourceGeneration source_generation,
                                                     bool retain_predecessor) noexcept
{
    if (!m_candidate_active) {
        return core::DiagnosticResult<void>::failure(
            {.code = "assets.mandatory_publication_candidate_inactive",
             .message = "Mandatory publication candidate is no longer active"});
    }
    if (source_generation != m_assets.source_generation_on_owner()) {
        m_assets.record_lifecycle_telemetry_on_owner(
            core::AssetTelemetryEventKind::MandatoryPublicationStaleGenerationRejected,
            publication_diagnostic_code(m_kind));
        rollback_candidate_on_owner();
        return core::DiagnosticResult<void>::failure(
            {.code = "assets.mandatory_publication_stale_source_generation",
             .message = "Mandatory publication candidate belongs to a retired source generation"});
    }

    m_assets.commit_candidate_leases_on_owner(m_kind, retain_predecessor);
    m_candidate_active = false;
    m_assets.record_lifecycle_telemetry_on_owner(
        core::AssetTelemetryEventKind::MandatoryPublicationCommitted,
        publication_diagnostic_code(m_kind));
    return core::DiagnosticResult<void>::success();
}

void MandatoryPublicationScope::rollback_candidate_on_owner() noexcept
{
    if (!m_candidate_active)
        return;
    m_assets.rollback_candidate_leases_on_owner(m_kind);
    m_candidate_active = false;
    m_assets.record_lifecycle_telemetry_on_owner(
        core::AssetTelemetryEventKind::MandatoryPublicationRolledBack,
        publication_diagnostic_code(m_kind));
}

void MandatoryPublicationScope::release_predecessor_on_owner() noexcept
{
    if (m_kind == AssetLeaseLookupScope::Runtime &&
        m_assets.has_previous_published_leases_on_owner()) {
        m_assets.clear_previous_published_leases_on_owner(m_kind);
        m_assets.record_lifecycle_telemetry_on_owner(
            core::AssetTelemetryEventKind::MandatoryPredecessorReleased,
            publication_diagnostic_code(m_kind));
    }
}

void MandatoryPublicationScope::clear_on_owner() noexcept
{
    rollback_candidate_on_owner();
    m_assets.clear_published_leases_on_owner(m_kind);
}

RuntimeMandatoryPublicationTransaction::RuntimeMandatoryPublicationTransaction(
    MandatoryAssetGate& gate, MandatoryPublicationTransaction transaction) noexcept
    : m_gate(&gate), m_transaction(std::move(transaction))
{
}

RuntimeMandatoryPublicationTransaction::~RuntimeMandatoryPublicationTransaction()
{
    rollback_on_owner();
}

RuntimeMandatoryPublicationTransaction::RuntimeMandatoryPublicationTransaction(
    RuntimeMandatoryPublicationTransaction&& other) noexcept
    : m_gate(std::exchange(other.m_gate, nullptr)), m_transaction(std::move(other.m_transaction))
{
}

RuntimeMandatoryPublicationTransaction& RuntimeMandatoryPublicationTransaction::operator=(
    RuntimeMandatoryPublicationTransaction&& other) noexcept
{
    if (this == &other)
        return *this;
    rollback_on_owner();
    m_gate = std::exchange(other.m_gate, nullptr);
    m_transaction = std::move(other.m_transaction);
    return *this;
}

core::DiagnosticResult<void>
RuntimeMandatoryPublicationTransaction::commit_on_owner(bool retain_predecessor) noexcept
{
    if (m_gate == nullptr || !m_transaction) {
        return core::DiagnosticResult<void>::failure(
            {.code = "assets.mandatory_runtime_transaction_inactive",
             .message = "Runtime mandatory publication transaction is no longer active"});
    }
    auto residency = m_gate->validate_spatial_residency_on_owner(retain_predecessor);
    if (!residency) {
        rollback_on_owner();
        return residency;
    }
    auto committed = m_transaction->commit_on_owner(retain_predecessor);
    if (!committed) {
        m_gate->abandon_ready_transaction_on_owner();
        m_gate = nullptr;
        m_transaction.reset();
        return committed;
    }
    m_gate->commit_ready_transaction_on_owner();
    m_gate = nullptr;
    m_transaction.reset();
    return core::DiagnosticResult<void>::success();
}

void RuntimeMandatoryPublicationTransaction::rollback_on_owner() noexcept
{
    if (m_gate == nullptr)
        return;
    if (m_transaction)
        m_transaction->rollback_on_owner();
    m_gate->abandon_ready_transaction_on_owner();
    m_transaction.reset();
    m_gate = nullptr;
}

struct MandatoryAssetGate::Impl {
    explicit Impl(AssetManager& manager) noexcept
        : assets(manager), publication(manager, AssetLeaseLookupScope::Runtime), prefetch(manager)
    {
    }

    core::DiagnosticResult<void> rebuild_index_on_owner(AssetSourceGeneration generation,
                                                        bool invalidate_spatial = true)
    {
        if (package == nullptr) {
            return core::DiagnosticResult<void>::failure(
                {.code = "assets.mandatory_gate_package_unbound",
                 .message = "Mandatory asset dependency collection requires a bound compiled "
                            "package"});
        }

        last_prefetch_plan.reset();
        auto index = StructuredAssetDependencyIndex::build(*package, active_renderer_variant,
                                                           generation, active_locale, voice_locale);
        if (invalidate_spatial)
            published_stages.reset();
        dependency_generation = generation;
        dependency_index.emplace(index);
        collector.emplace(std::move(index));
        return core::DiagnosticResult<void>::success();
    }

    MandatoryAssetDependencyContext
    context_for(const core::RuntimePresentationSnapshot& snapshot) const
    {
        MandatoryAssetDependencyContext context;
        context.current_presentation = &snapshot;
        if (snapshot.mode != core::PresentationRuntimeMode::Ended) {
            context.required_system_layouts.push_back(core::compiled::SystemLayoutRole::GameHud);
            context.required_system_layouts.push_back(
                core::compiled::SystemLayoutRole::CommandBuilder);
            context.required_system_layouts.push_back(core::compiled::SystemLayoutRole::Dialogue);
            context.required_system_layouts.push_back(core::compiled::SystemLayoutRole::SceneText);
            context.required_system_layouts.push_back(
                core::compiled::SystemLayoutRole::SceneChoice);
        }
        return context;
    }

    template<class Root>
    runtime::FlowPredictionProjection predict_useful(const Root& root,
                                                     const runtime::FlowPredictionContext& context)
    {
        if (package == nullptr)
            return {};

        constexpr std::size_t initial_wave = 64;
        std::size_t limit = initial_wave;
        for (;;) {
            runtime::FlowPredictor predictor(package->project(), limit);
            auto projection = predictor.predict(root, context);
            // Only expand to deeper waves when traversal stopped strictly at the caller's wave
            // horizon. Global structural_ceiling saturation cannot be relieved by raising limit.
            if (!projection.wave_limit_reached || projection.structural_ceiling_reached ||
                !dependency_index || limit >= runtime::FlowPredictor::structural_ceiling)
                return projection;

            auto wave_plan = resolve_flow_prediction(*dependency_index, projection);
            if (prefetch.would_exhaust_warm_budget_on_owner(wave_plan)) {
                // This is normal budget-driven horizon pruning, not a pathological structural
                // truncation. Keep the partial ranked projection without surfacing a warning.
                projection.diagnostics.erase(
                    std::remove_if(projection.diagnostics.begin(), projection.diagnostics.end(),
                                   [](const auto& diagnostic) {
                                       return diagnostic.code ==
                                              "assets.flow_prediction_structural_limit";
                                   }),
                    projection.diagnostics.end());
                return projection;
            }
            limit = std::min(limit * 2, runtime::FlowPredictor::structural_ceiling);
        }
    }

    struct AdjacentPredictionKey {
        std::optional<core::RoomId> snapshot_room;
        std::optional<core::RoomId> context_room;
        std::vector<runtime::FlowPredictionGlobalProperty> global_properties;
        std::vector<runtime::FlowPredictionConditionFact> condition_facts;
        std::vector<runtime::ProspectiveRoomEntryPredictionRoot> prospective_room_entries;
        std::vector<runtime::ResidentRoomPredictionRoot> future_resident_rooms;
        bool operator==(const AdjacentPredictionKey&) const = default;
    };

    void clear_adjacent_prediction_cache() noexcept
    {
        adjacent_prediction_plan = {};
        adjacent_prediction_key.reset();
        adjacent_prediction_budget_truncated = false;
    }

    void append_adjacent_room_predictions(const core::RuntimePresentationSnapshot& snapshot)
    {
        if (package == nullptr || !dependency_index || !snapshot.current_room) {
            clear_adjacent_prediction_cache();
            return;
        }
        AdjacentPredictionKey next_key{
            .snapshot_room = snapshot.current_room,
            .context_room = prediction_context.current_room,
            .global_properties = prediction_context.global_properties,
            .condition_facts = prediction_context.condition_facts,
            .prospective_room_entries = prediction_context.prospective_room_entries,
            .future_resident_rooms = prediction_context.future_resident_rooms,
        };
        if (!adjacent_prediction_budget_truncated && adjacent_prediction_key &&
            *adjacent_prediction_key == next_key)
            return;

        adjacent_prediction_plan = {};
        adjacent_prediction_budget_truncated = false;
        for (const auto& root : prediction_context.prospective_room_entries) {
            if (!root.source_room || *root.source_room != *snapshot.current_room)
                continue;
            auto projection = predict_useful(root, prediction_context);
            adjacent_prediction_budget_truncated |=
                projection.wave_limit_reached && !projection.structural_ceiling_reached;
            auto plan = resolve_flow_prediction(*dependency_index, projection);
            core::append_diagnostics(adjacent_prediction_plan.diagnostics,
                                     std::move(plan.diagnostics));
            adjacent_prediction_plan.structural_limit_reached |= plan.structural_limit_reached;
            for (auto& candidate : plan.candidates) {
                // Choosing this exit is itself speculative, so even deterministic work inside the
                // prospective successful transition remains PossibleNext from the current Room.
                candidate.prediction = PrefetchPredictionKind::PossibleNext;
                adjacent_prediction_plan.candidates.push_back(std::move(candidate));
            }
#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
            adjacent_prediction_plan.opaque_frontiers.insert(
                adjacent_prediction_plan.opaque_frontiers.end(),
                std::make_move_iterator(plan.opaque_frontiers.begin()),
                std::make_move_iterator(plan.opaque_frontiers.end()));
#endif
        }
        adjacent_prediction_key = std::move(next_key);
    }

    void rebuild_detached_predictions()
    {
        active_interaction_prediction.reset();
        active_room_transition_prediction.reset();
        detached_predictions.clear();
        detached_suspended_predictions.clear();
        suspended_predictions.clear();
        if (package == nullptr || !dependency_index)
            return;
        if (prediction_context.active_interaction)
            active_interaction_prediction =
                predict_useful(*prediction_context.active_interaction, prediction_context);
        if (prediction_context.active_room_transition)
            active_room_transition_prediction =
                predict_useful(*prediction_context.active_room_transition, prediction_context);
        suspended_predictions.reserve(prediction_context.suspended_scenes.size() +
                                      prediction_context.suspended_dialogues.size() +
                                      prediction_context.suspended_interactions.size() +
                                      prediction_context.suspended_room_transitions.size());
        detached_predictions.reserve(prediction_context.detached_scenes.size() +
                                     prediction_context.detached_dialogues.size());
        detached_suspended_predictions.reserve(
            prediction_context.detached_suspended_scenes.size() +
            prediction_context.detached_suspended_dialogues.size());
        const auto mark_suspended = [](runtime::FlowPredictionProjection projection) {
            for (auto& entry : projection.entries) {
                entry.confidence = runtime::FlowPredictionConfidence::Alternative;
                entry.execution_distance += 3;
            }
            return projection;
        };
        // Suspended awaited callers resume only after the active child returns. The child can
        // mutate every authoritative fact admitted by prediction, so do not reuse the current
        // publication's values while projecting these future continuations.
        const runtime::FlowPredictionContext suspended_context{};
        for (const auto& root : prediction_context.suspended_scenes)
            suspended_predictions.push_back(
                mark_suspended(predict_useful(root, suspended_context)));
        for (const auto& root : prediction_context.suspended_dialogues)
            suspended_predictions.push_back(
                mark_suspended(predict_useful(root, suspended_context)));
        for (const auto& root : prediction_context.suspended_interactions)
            suspended_predictions.push_back(
                mark_suspended(predict_useful(root, suspended_context)));
        for (const auto& root : prediction_context.suspended_room_transitions)
            suspended_predictions.push_back(
                mark_suspended(predict_useful(root, suspended_context)));
        const auto mark_detached = [](runtime::FlowPredictionProjection projection) {
            for (auto& entry : projection.entries) {
                entry.provenance.root_kind = runtime::FlowPredictionRootKind::DetachedFlowExecution;
                // A live detached branch runs in parallel with foreground Flow. Its current slice
                // remains Expected, but successors beyond that root are speculative future work
                // and must not recursively dominate nearer foreground continuation.
                if (entry.provenance.points.size() > 1) {
                    entry.confidence = runtime::FlowPredictionConfidence::Alternative;
                    entry.execution_distance += 2;
                }
            }
            for (auto& frontier : projection.opaque_frontiers)
                frontier.provenance.root_kind =
                    runtime::FlowPredictionRootKind::DetachedFlowExecution;
            return projection;
        };
        for (const auto& root : prediction_context.detached_scenes)
            detached_predictions.push_back(mark_detached(predict_useful(root, prediction_context)));
        for (const auto& root : prediction_context.detached_dialogues)
            detached_predictions.push_back(mark_detached(predict_useful(root, prediction_context)));
        const auto mark_detached_suspended = [&](runtime::FlowPredictionProjection projection) {
            projection = mark_detached(std::move(projection));
            for (auto& entry : projection.entries) {
                entry.confidence = runtime::FlowPredictionConfidence::Alternative;
                entry.execution_distance += 3;
            }
            return projection;
        };
        for (const auto& root : prediction_context.detached_suspended_scenes)
            detached_suspended_predictions.push_back(
                mark_detached_suspended(predict_useful(root, suspended_context)));
        for (const auto& root : prediction_context.detached_suspended_dialogues)
            detached_suspended_predictions.push_back(
                mark_detached_suspended(predict_useful(root, suspended_context)));
    }

    PrefetchPlan speculative_plan() const
    {
        auto result = adjacent_prediction_plan;
        core::append_diagnostics(result.diagnostics, dependencies.diagnostics);
        if (package == nullptr || !dependency_index)
            return result;

        if (resident_prediction) {
            auto resident_plan = resolve_flow_prediction(*dependency_index, *resident_prediction);
            core::append_diagnostics(result.diagnostics, std::move(resident_plan.diagnostics));
            result.structural_limit_reached |= resident_plan.structural_limit_reached;
            result.candidates.insert(result.candidates.end(),
                                     std::make_move_iterator(resident_plan.candidates.begin()),
                                     std::make_move_iterator(resident_plan.candidates.end()));
#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
            result.opaque_frontiers.insert(
                result.opaque_frontiers.end(),
                std::make_move_iterator(resident_plan.opaque_frontiers.begin()),
                std::make_move_iterator(resident_plan.opaque_frontiers.end()));
#endif
        }

        const runtime::FlowPredictionProjection* projection = nullptr;
        if (active_scene_prediction)
            projection = &*active_scene_prediction;
        else if (active_dialogue_prediction)
            projection = &*active_dialogue_prediction;
        else if (active_interaction_prediction)
            projection = &*active_interaction_prediction;
        else if (active_room_transition_prediction)
            projection = &*active_room_transition_prediction;
        else if (!runtime_prediction_observed && !entry_prediction.entries.empty())
            projection = &entry_prediction;
        if (projection != nullptr) {
            auto plan = resolve_flow_prediction(*dependency_index, *projection);
            core::append_diagnostics(result.diagnostics, std::move(plan.diagnostics));
            result.structural_limit_reached |= plan.structural_limit_reached;
            result.candidates.insert(result.candidates.end(),
                                     std::make_move_iterator(plan.candidates.begin()),
                                     std::make_move_iterator(plan.candidates.end()));
#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
            result.opaque_frontiers.insert(result.opaque_frontiers.end(),
                                           std::make_move_iterator(plan.opaque_frontiers.begin()),
                                           std::make_move_iterator(plan.opaque_frontiers.end()));
#endif
        }
        for (const auto& suspended : suspended_predictions) {
            auto plan = resolve_flow_prediction(*dependency_index, suspended);
            core::append_diagnostics(result.diagnostics, std::move(plan.diagnostics));
            result.structural_limit_reached |= plan.structural_limit_reached;
            result.candidates.insert(result.candidates.end(),
                                     std::make_move_iterator(plan.candidates.begin()),
                                     std::make_move_iterator(plan.candidates.end()));
#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
            result.opaque_frontiers.insert(result.opaque_frontiers.end(),
                                           std::make_move_iterator(plan.opaque_frontiers.begin()),
                                           std::make_move_iterator(plan.opaque_frontiers.end()));
#endif
        }
        for (const auto& detached : detached_predictions) {
            auto plan = resolve_flow_prediction(*dependency_index, detached);
            core::append_diagnostics(result.diagnostics, std::move(plan.diagnostics));
            result.structural_limit_reached |= plan.structural_limit_reached;
            for (auto& candidate : plan.candidates) {
                // Detached execution is a parallel live branch. Preserve Expected confidence for
                // its current content, but keep equal-distance ties behind the foreground root so
                // detached work cannot systematically crowd it out.
                ++candidate.execution_order;
                result.candidates.push_back(std::move(candidate));
            }
#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
            result.opaque_frontiers.insert(result.opaque_frontiers.end(),
                                           std::make_move_iterator(plan.opaque_frontiers.begin()),
                                           std::make_move_iterator(plan.opaque_frontiers.end()));
#endif
        }
        for (const auto& suspended : detached_suspended_predictions) {
            auto plan = resolve_flow_prediction(*dependency_index, suspended);
            core::append_diagnostics(result.diagnostics, std::move(plan.diagnostics));
            result.structural_limit_reached |= plan.structural_limit_reached;
            for (auto& candidate : plan.candidates) {
                // This continuation remains part of a detached branch and cannot resume until the
                // detached child above it returns. Its projection is already Alternative/+3;
                // preserve the detached tie-break as well.
                ++candidate.execution_order;
                result.candidates.push_back(std::move(candidate));
            }
#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
            result.opaque_frontiers.insert(result.opaque_frontiers.end(),
                                           std::make_move_iterator(plan.opaque_frontiers.begin()),
                                           std::make_move_iterator(plan.opaque_frontiers.end()));
#endif
        }
        return result;
    }

#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
    void record_prefetch_replacement_on_owner(
        std::optional<PrefetchGenerationId> previous_generation,
        const PrefetchSubmissionReport& report,
        std::optional<core::PresentationSnapshotRevision> presentation_revision) noexcept
    {
        auto* sink = assets.asset_profiler_sink_on_owner();
        if (sink == nullptr)
            return;

        // The planner has already attached/retagged the new interests before this telemetry
        // handoff. Retire the prior logical generation first so the profiler's active-generation
        // view advances atomically to the replacement record below.
        if (previous_generation && *previous_generation != report.generation)
            sink->record_prefetch_generation_released(*previous_generation);

        core::AssetProfilerPrefetchGenerationRecord record;
        record.generation = report.generation;
        record.presentation_revision = presentation_revision;
        record.expected_next_count = report.expected_count;
        record.possible_next_count = report.possible_count;
        record.horizon_outcome =
            report.structural_limit_reached
                ? core::AssetProfilerPredictionHorizonOutcome::StructuralLimitReached
            : report.budget_exhausted
                ? core::AssetProfilerPredictionHorizonOutcome::WarmBudgetExhausted
                : core::AssetProfilerPredictionHorizonOutcome::UsefulFrontierExhausted;
        record.prediction_plan.reserve(report.ranked_candidates.size());
        for (const auto& candidate : report.ranked_candidates) {
            core::AssetProfilerPrefetchPlanEntry plan_entry;
            plan_entry.cache_key = candidate.descriptor.cache_key;
            plan_entry.prediction = candidate.prediction == PrefetchPredictionKind::ExpectedNext
                                        ? core::PrefetchPredictionKind::ExpectedNext
                                        : core::PrefetchPredictionKind::PossibleNext;
            plan_entry.execution_distance = candidate.execution_distance;
            plan_entry.execution_order = candidate.execution_order;
            plan_entry.dependency_priority = candidate.dependency_priority;
            plan_entry.estimated_cost = candidate.estimated_cost;
            plan_entry.cost_estimate =
                candidate.cost_estimate == PrefetchCostEstimateKind::Metadata
                    ? core::AssetProfilerPredictionCostEstimateKind::Metadata
                    : core::AssetProfilerPredictionCostEstimateKind::Conservative;
            for (const auto& provenance : candidate.provenance) {
                core::AssetProfilerPredictionProvenance flattened;
                flattened.root = prediction_root(provenance.root_kind);
                if (provenance.room)
                    flattened.room = provenance.room->text();
                if (provenance.exit)
                    flattened.exit = provenance.exit->text();
                flattened.supplemental_hint_id = provenance.supplemental_hint_id;
                flattened.reason_chain.reserve(provenance.points.size());
                for (const auto& point : provenance.points)
                    flattened.reason_chain.push_back(prediction_point_name(point));
                plan_entry.provenance.push_back(std::move(flattened));
            }
            record.prediction_plan.push_back(std::move(plan_entry));
        }
        for (const auto& frontier : report.opaque_frontiers) {
            core::AssetProfilerOpaquePredictionFrontier flattened;
            flattened.root = prediction_root(frontier.provenance.root_kind);
            if (frontier.provenance.room)
                flattened.room = frontier.provenance.room->text();
            if (frontier.provenance.exit)
                flattened.exit = frontier.provenance.exit->text();
            flattened.supplemental_hint_id = frontier.provenance.supplemental_hint_id;
            flattened.attachment_point = prediction_point_name(frontier.attachment_point);
            flattened.reason_chain.reserve(frontier.provenance.points.size());
            for (const auto& point : frontier.provenance.points)
                flattened.reason_chain.push_back(prediction_point_name(point));
            const auto duplicate =
                std::ranges::find_if(record.opaque_frontiers, [&](const auto& existing) {
                    return existing.root == flattened.root && existing.room == flattened.room &&
                           existing.exit == flattened.exit &&
                           existing.supplemental_hint_id == flattened.supplemental_hint_id &&
                           existing.attachment_point == flattened.attachment_point &&
                           existing.reason_chain == flattened.reason_chain;
                });
            if (duplicate == record.opaque_frontiers.end())
                record.opaque_frontiers.push_back(std::move(flattened));
        }
        const auto append_entry = [&](const PrefetchSubmissionEntry& entry) {
            record.submitted_entries.push_back(
                {.cache_key = entry.cache_key,
                 .prediction = entry.prediction == PrefetchPredictionKind::ExpectedNext
                                   ? core::PrefetchPredictionKind::ExpectedNext
                                   : core::PrefetchPredictionKind::PossibleNext});
        };
        for (const auto& entry : report.submitted_entries)
            append_entry(entry);
        // The profiler generation record predates planner reconciliation and models the interests
        // active in one logical generation. Retained tickets therefore belong in this existing
        // collection even though the planner report distinguishes them from newly submitted work.
        for (const auto& entry : report.retained_entries)
            append_entry(entry);

        const auto append_failure = [&](const AssetCacheKey& cache_key,
                                        PrefetchPredictionKind prediction,
                                        const core::Diagnostic& diagnostic) {
            record.submission_failures.push_back(
                {.cache_key = cache_key,
                 .prediction = prediction == PrefetchPredictionKind::ExpectedNext
                                   ? core::PrefetchPredictionKind::ExpectedNext
                                   : core::PrefetchPredictionKind::PossibleNext,
                 .diagnostic = diagnostic});
        };
        for (const auto& failure : report.failures)
            append_failure(failure.cache_key, failure.prediction, failure.diagnostic);
        for (const auto& rejection : report.admission_rejections)
            append_failure(rejection.cache_key, rejection.prediction, rejection.diagnostic);
        sink->record_prefetch_generation(std::move(record));
    }
#endif

    // Repeated presentation publications need not retag the same speculative interests.
    // Reconcile again if the policy changes or previously rejected work may now fit.
    std::optional<core::Diagnostic>
    reconcile_prefetch_on_owner(PrefetchPlan plan,
                                std::optional<core::PresentationSnapshotRevision> revision)
    {
        const auto residency = assets.prefetch_planning_residency_on_owner();
        const auto previous_generation = prefetch.active_generation_on_owner();
        if (previous_generation && last_prefetch_plan && last_prefetch_residency &&
            last_prefetch_residency->policy == residency.policy &&
            (!last_prefetch_rejected || last_prefetch_residency->warm == residency.warm) &&
            equivalent_prefetch_plans(*last_prefetch_plan, plan))
            return std::nullopt;

        auto submitted = prefetch.replace_generation_on_owner(plan);
        if (!submitted)
            return std::move(submitted).error();
        const auto& report = submitted.value();
        last_prefetch_rejected = report.budget_exhausted || !report.admission_rejections.empty();
        last_prefetch_residency = assets.prefetch_planning_residency_on_owner();
        // Retry actual submission failures, rather than caching a failed plan.
        if (report.failures.empty())
            last_prefetch_plan = std::move(plan);
        else
            last_prefetch_plan.reset();
#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
        record_prefetch_replacement_on_owner(previous_generation, report, revision);
#else
        (void)revision;
#endif
        return std::nullopt;
    }

    std::optional<PrefetchPlan> last_prefetch_plan;
    std::optional<PrefetchPlanningResidencySnapshot> last_prefetch_residency;
    bool last_prefetch_rejected = false;

    AssetManager& assets;
    MandatoryPublicationScope publication;
    PrefetchPlanner prefetch;
    const core::LoadedCompiledPackage* package = nullptr;
    std::string active_renderer_variant;
    std::string active_locale;
    std::optional<std::string> voice_locale;
    std::optional<StructuredAssetDependencyIndex> dependency_index;
    std::optional<MandatoryAssetDependencyCollector> collector;
    runtime::FlowPredictionProjection entry_prediction;
    std::optional<runtime::ActiveScenePredictionRoot> active_scene_root;
    std::optional<runtime::FlowPredictionProjection> active_scene_prediction;
    std::optional<runtime::ActiveDialoguePredictionRoot> active_dialogue_root;
    std::optional<runtime::FlowPredictionProjection> active_dialogue_prediction;
    std::optional<runtime::FlowPredictionProjection> active_interaction_prediction;
    std::optional<runtime::FlowPredictionProjection> active_room_transition_prediction;
    std::optional<runtime::ResidentRoomPredictionRoot> resident_root;
    std::optional<runtime::FlowPredictionProjection> resident_prediction;
    std::vector<runtime::FlowPredictionProjection> suspended_predictions;
    std::vector<runtime::FlowPredictionProjection> detached_predictions;
    std::vector<runtime::FlowPredictionProjection> detached_suspended_predictions;
    runtime::FlowPredictionContext prediction_context;
    bool runtime_prediction_observed = false;
    AssetSourceGeneration dependency_generation;
    std::optional<MandatoryAssetRequestGroup> group;
    MandatoryAssetDependencyClosure dependencies;
    // Bound diagnostics even if a dynamic expression emits arbitrarily many IDs.
    std::set<core::AssetId> reported_unavailable_text_icons;
    core::Diagnostics text_icon_advisories;
    void note_unavailable_text_icons(const MandatoryAssetDependencyClosure& closure)
    {
        for (const auto& id : closure.unavailable_text_icons) {
            if (reported_unavailable_text_icons.size() >= 256)
                break;
            if (reported_unavailable_text_icons.insert(id).second)
                text_icon_advisories.push_back(
                    {.code = "assets.active_text_icon_unavailable",
                     .message = "Inline icon '" + id.text() +
                                "' is not a packaged Image Asset; declare dynamic icon Assets "
                                "in additionalDependencies.",
                     .severity = core::ErrorSeverity::Warning});
        }
    }
    PrefetchPlan adjacent_prediction_plan;
    std::optional<AdjacentPredictionKey> adjacent_prediction_key;
    bool adjacent_prediction_budget_truncated = false;
    std::optional<core::PresentationSnapshotRevision> snapshot_revision;
    std::shared_ptr<const core::StageSnapshot> published_stages;
    std::optional<core::RuntimePresentationSnapshot> pending_snapshot;
    std::optional<core::RuntimePresentationSnapshot> cold_predecessor;
    std::optional<core::RuntimePresentationSnapshot> latest_snapshot;
    std::vector<core::AssetId> deferred_videos;
    std::uint64_t deferred_video_wait_generation = 0;
    // Every video operation admitted with the candidate. Preparing a deferred video restarts the
    // group, which must then regain all of them; Load and Rollback can admit several at once.
    std::vector<core::PresentationOperation> candidate_video_operations;
    bool transaction_active = false;
};

MandatoryAssetGate::MandatoryAssetGate(AssetManager& assets) noexcept
    : m_impl(std::make_unique<Impl>(assets))
{
}

MandatoryAssetGate::~MandatoryAssetGate()
{
    if (m_impl != nullptr)
        clear_package_on_owner();
}
MandatoryAssetGate::MandatoryAssetGate(MandatoryAssetGate&&) noexcept = default;
MandatoryAssetGate& MandatoryAssetGate::operator=(MandatoryAssetGate&& other) noexcept
{
    if (this == &other)
        return *this;
    if (m_impl != nullptr)
        clear_package_on_owner();
    m_impl = std::move(other.m_impl);
    return *this;
}

core::DiagnosticResult<void> MandatoryAssetGate::bind_package_on_owner(
    const core::LoadedCompiledPackage& package, std::string_view active_renderer_variant,
    AssetSourceGeneration generation, std::string_view active_locale,
    std::optional<std::string_view> voice_locale)
{
    rollback_candidate_on_owner();
    m_impl->reported_unavailable_text_icons.clear();
    m_impl->text_icon_advisories.clear();
#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
    const auto released_generation = m_impl->prefetch.active_generation_on_owner();
#endif
    m_impl->prefetch.clear_on_owner();
    m_impl->last_prefetch_plan.reset();
#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
    if (released_generation) {
        if (auto* sink = m_impl->assets.asset_profiler_sink_on_owner())
            sink->record_prefetch_generation_released(*released_generation);
    }
#endif
    m_impl->active_renderer_variant = std::string(active_renderer_variant);
    m_impl->active_locale = std::string(active_locale);
    m_impl->voice_locale = voice_locale ? std::optional<std::string>{*voice_locale} : std::nullopt;
    if (generation != m_impl->assets.source_generation_on_owner()) {
        m_impl->dependency_index.reset();
        m_impl->collector.reset();
        m_impl->entry_prediction = {};
        m_impl->clear_adjacent_prediction_cache();
        m_impl->active_scene_root.reset();
        m_impl->active_scene_prediction.reset();
        m_impl->active_dialogue_root.reset();
        m_impl->active_dialogue_prediction.reset();
        m_impl->active_interaction_prediction.reset();
        m_impl->active_room_transition_prediction.reset();
        m_impl->resident_root.reset();
        m_impl->resident_prediction.reset();
        m_impl->suspended_predictions.clear();
        m_impl->detached_predictions.clear();
        m_impl->detached_suspended_predictions.clear();
        m_impl->prediction_context = {};
        m_impl->published_stages.reset();
        m_impl->latest_snapshot.reset();
        m_impl->runtime_prediction_observed = false;
        m_impl->package = nullptr;
        return core::DiagnosticResult<void>::failure(
            {.code = "assets.mandatory_gate_stale_source_generation",
             .message = "Mandatory asset dependency collection targets a stale source generation"});
    }
    auto index =
        StructuredAssetDependencyIndex::build(package, m_impl->active_renderer_variant, generation,
                                              m_impl->active_locale, m_impl->voice_locale);
    m_impl->package = &package;
    m_impl->dependency_generation = generation;
    m_impl->dependency_index.emplace(index);
    m_impl->collector.emplace(index);

    // The tracer uses the package entrypoint as its read-only prediction root. Submission still
    // waits for the normal mandatory publication commit boundary.
    m_impl->entry_prediction = m_impl->predict_useful(package.project().entrypoint(), {});
    m_impl->clear_adjacent_prediction_cache();
    m_impl->active_scene_root.reset();
    m_impl->active_scene_prediction.reset();
    m_impl->active_dialogue_root.reset();
    m_impl->active_dialogue_prediction.reset();
    m_impl->active_interaction_prediction.reset();
    m_impl->active_room_transition_prediction.reset();
    m_impl->resident_root.reset();
    m_impl->resident_prediction.reset();
    m_impl->suspended_predictions.clear();
    m_impl->detached_predictions.clear();
    m_impl->detached_suspended_predictions.clear();
    m_impl->prediction_context = {};
    m_impl->published_stages.reset();
    m_impl->latest_snapshot.reset();
    m_impl->runtime_prediction_observed = false;
    return core::DiagnosticResult<void>::success();
}

core::DiagnosticResult<void> MandatoryAssetGate::set_active_locale_on_owner(std::string_view locale)
{
    if (m_impl->active_locale == locale)
        return core::DiagnosticResult<void>::success();
    if (m_impl->package == nullptr) {
        return core::DiagnosticResult<void>::failure(
            {.code = "assets.mandatory_gate_package_unbound",
             .message =
                 "Cannot change localized Asset resolution without a bound compiled package"});
    }

    rollback_candidate_on_owner();
    m_impl->prefetch.clear_on_owner();
    m_impl->last_prefetch_plan.reset();
    m_impl->active_locale = std::string(locale);
    auto rebuilt = m_impl->rebuild_index_on_owner(m_impl->assets.source_generation_on_owner());
    if (!rebuilt)
        return rebuilt;

    m_impl->entry_prediction = m_impl->predict_useful(m_impl->package->project().entrypoint(), {});
    if (m_impl->active_scene_root)
        m_impl->active_scene_prediction =
            m_impl->predict_useful(*m_impl->active_scene_root, m_impl->prediction_context);
    if (m_impl->active_dialogue_root)
        m_impl->active_dialogue_prediction =
            m_impl->predict_useful(*m_impl->active_dialogue_root, m_impl->prediction_context);
    if (m_impl->resident_root)
        m_impl->resident_prediction =
            m_impl->predict_useful(*m_impl->resident_root, m_impl->prediction_context);
    m_impl->rebuild_detached_predictions();
    m_impl->clear_adjacent_prediction_cache();
    if (m_impl->latest_snapshot)
        m_impl->append_adjacent_room_predictions(*m_impl->latest_snapshot);
    return core::DiagnosticResult<void>::success();
}

core::DiagnosticResult<void>
MandatoryAssetGate::set_voice_locale_on_owner(std::optional<std::string_view> locale)
{
    if (m_impl->voice_locale == locale)
        return core::DiagnosticResult<void>::success();
    if (!m_impl->package || m_impl->group || m_impl->transaction_active ||
        m_impl->dependency_generation != m_impl->assets.source_generation_on_owner()) {
        return core::DiagnosticResult<void>::failure(
            {.code = "assets.mandatory_gate_voice_locale_not_ready",
             .message = "Voice locale requires a settled, current compiled package"});
    }
    m_impl->voice_locale = locale ? std::optional<std::string>{*locale} : std::nullopt;
    auto rebuilt = m_impl->rebuild_index_on_owner(m_impl->dependency_generation, false);
    if (!rebuilt)
        return rebuilt;

    m_impl->entry_prediction = m_impl->predict_useful(m_impl->package->project().entrypoint(), {});
    if (m_impl->active_scene_root)
        m_impl->active_scene_prediction =
            m_impl->predict_useful(*m_impl->active_scene_root, m_impl->prediction_context);
    if (m_impl->active_dialogue_root)
        m_impl->active_dialogue_prediction =
            m_impl->predict_useful(*m_impl->active_dialogue_root, m_impl->prediction_context);
    if (m_impl->resident_root)
        m_impl->resident_prediction =
            m_impl->predict_useful(*m_impl->resident_root, m_impl->prediction_context);
    m_impl->rebuild_detached_predictions();
    m_impl->clear_adjacent_prediction_cache();
    if (m_impl->latest_snapshot)
        m_impl->append_adjacent_room_predictions(*m_impl->latest_snapshot);
    // Voice selection changes future demand, not the current presentation or its pinned leases.
    if (m_impl->latest_snapshot) {
        (void)m_impl->reconcile_prefetch_on_owner(m_impl->speculative_plan(),
                                                  m_impl->latest_snapshot->revision);
    }
    return core::DiagnosticResult<void>::success();
}

void MandatoryAssetGate::clear_package_on_owner() noexcept
{
    rollback_candidate_on_owner();
    m_impl->reported_unavailable_text_icons.clear();
    m_impl->text_icon_advisories.clear();
#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
    const auto released_generation = m_impl->prefetch.active_generation_on_owner();
#endif
    m_impl->prefetch.clear_on_owner();
    m_impl->last_prefetch_plan.reset();
#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
    if (released_generation) {
        if (auto* sink = m_impl->assets.asset_profiler_sink_on_owner())
            sink->record_prefetch_generation_released(*released_generation);
    }
#endif
    m_impl->dependency_index.reset();
    m_impl->collector.reset();
    m_impl->entry_prediction = {};
    m_impl->clear_adjacent_prediction_cache();
    m_impl->active_scene_root.reset();
    m_impl->active_scene_prediction.reset();
    m_impl->active_dialogue_root.reset();
    m_impl->active_dialogue_prediction.reset();
    m_impl->active_interaction_prediction.reset();
    m_impl->active_room_transition_prediction.reset();
    m_impl->resident_root.reset();
    m_impl->resident_prediction.reset();
    m_impl->suspended_predictions.clear();
    m_impl->detached_predictions.clear();
    m_impl->detached_suspended_predictions.clear();
    m_impl->prediction_context = {};
    m_impl->published_stages.reset();
    m_impl->latest_snapshot.reset();
    m_impl->runtime_prediction_observed = false;
    m_impl->package = nullptr;
    m_impl->active_renderer_variant.clear();
    m_impl->active_locale.clear();
    m_impl->voice_locale.reset();
    m_impl->publication.clear_on_owner();
}

bool MandatoryAssetGate::can_reuse_model_phase_on_owner(
    const core::RuntimePresentationSnapshot& snapshot) const
{
    return m_impl->collector && m_impl->latest_snapshot && m_impl->published_stages &&
           m_impl->latest_snapshot->stages == m_impl->published_stages && !m_impl->group &&
           !m_impl->transaction_active &&
           m_impl->dependency_generation == m_impl->assets.source_generation_on_owner() &&
           ::noveltea::detail::model_phase_only_update(*m_impl->latest_snapshot, snapshot);
}

void MandatoryAssetGate::commit_model_phase_on_owner(
    const core::RuntimePresentationSnapshot& snapshot)
{
    m_impl->latest_snapshot = snapshot;
    m_impl->published_stages = snapshot.stages;
}

MandatoryAssetGateResult MandatoryAssetGate::begin_on_owner(
    const core::RuntimePresentationSnapshot& snapshot,
    MandatoryAssetRequestGroup::Clock::time_point now,
    const core::RuntimePresentationSnapshot* cold_predecessor) noexcept
{
    if (!m_impl->collector) {
        return {.disposition = MandatoryAssetGateDisposition::Failed,
                .diagnostics = {group_diagnostic(
                    "assets.mandatory_gate_package_unbound",
                    "Mandatory asset dependency collection requires a bound compiled package")}};
    }

    const auto current_generation = m_impl->assets.source_generation_on_owner();
    if (m_impl->dependency_generation != current_generation) {
        // Dependency descriptors embed the source generation in their cache keys. Editor preview
        // asset staging can replace the project namespace after the package was indexed, so rebuild
        // before issuing mandatory requests; otherwise Ready request handles can be stored under a
        // stale descriptor key and become invisible to renderer lease lookup.
        rollback_candidate_on_owner();
#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
        const auto released_generation = m_impl->prefetch.active_generation_on_owner();
#endif
        m_impl->prefetch.clear_on_owner();
        m_impl->last_prefetch_plan.reset();
#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
        if (released_generation) {
            if (auto* sink = m_impl->assets.asset_profiler_sink_on_owner())
                sink->record_prefetch_generation_released(*released_generation);
        }
#endif
        auto rebuilt = m_impl->rebuild_index_on_owner(current_generation);
        if (!rebuilt) {
            return {.disposition = MandatoryAssetGateDisposition::Failed,
                    .diagnostics = {std::move(rebuilt).error()}};
        }
    }
    if (m_impl->group && m_impl->snapshot_revision == snapshot.revision)
        return gate_result(&*m_impl->group);

    rollback_candidate_on_owner();
    m_impl->latest_snapshot = snapshot;
    m_impl->dependencies = m_impl->collector->collect(m_impl->context_for(snapshot));
    m_impl->note_unavailable_text_icons(m_impl->dependencies);
    if (cold_predecessor) {
        // Startup can reach an operation before any predecessor has been
        // rendered. Both exact revisions must be resident in the same
        // candidate transaction, including source-only attachments.
        auto source = m_impl->collector->collect(m_impl->context_for(*cold_predecessor));
        m_impl->note_unavailable_text_icons(source);
        m_impl->dependencies.deferred_videos.merge(source.deferred_videos);
        core::append_diagnostics(m_impl->dependencies.diagnostics, std::move(source.diagnostics));
        for (auto& descriptor : source.requests) {
            const auto existing =
                std::ranges::find_if(m_impl->dependencies.requests, [&](const auto& current) {
                    return current.cache_key == descriptor.cache_key;
                });
            if (existing == m_impl->dependencies.requests.end()) {
                m_impl->dependencies.requests.push_back(std::move(descriptor));
            } else if (!descriptor.model_demands.empty()) {
                existing->model_demands.insert(existing->model_demands.end(),
                                               descriptor.model_demands.begin(),
                                               descriptor.model_demands.end());
            } else if (auto* texture = std::get_if<TextureAssetRequest>(&existing->request)) {
                if (const auto* incoming = std::get_if<TextureAssetRequest>(&descriptor.request))
                    texture->retain_alpha_coverage |= incoming->retain_alpha_coverage;
            }
        }
    }
    if (snapshot.mode != core::PresentationRuntimeMode::Room || !snapshot.current_room ||
        !m_impl->resident_root || m_impl->resident_root->room != *snapshot.current_room) {
        m_impl->resident_root.reset();
        m_impl->resident_prediction.reset();
    }
    m_impl->append_adjacent_room_predictions(snapshot);
    if (!m_impl->dependencies.diagnostics.empty()) {
        return {.disposition = MandatoryAssetGateDisposition::Failed,
                .diagnostics = m_impl->dependencies.diagnostics};
    }
    if (!m_impl->dependencies.deferred_videos.empty()) {
        m_impl->snapshot_revision = snapshot.revision;
        m_impl->pending_snapshot = snapshot;
        if (cold_predecessor)
            m_impl->cold_predecessor = *cold_predecessor;
        m_impl->deferred_videos.assign(m_impl->dependencies.deferred_videos.begin(),
                                       m_impl->dependencies.deferred_videos.end());
        ++m_impl->deferred_video_wait_generation;
        return {.disposition = MandatoryAssetGateDisposition::Pending, .diagnostics = {}};
    }
    m_impl->snapshot_revision = snapshot.revision;
    m_impl->pending_snapshot = snapshot;
    if (cold_predecessor)
        m_impl->cold_predecessor = *cold_predecessor;
    m_impl->group.emplace(
        m_impl->assets, m_impl->dependencies.requests,
        MandatoryAssetGroupOptions{.phase = core::LoadingPhase::LoadingRuntimeDemand,
                                   .reason = AssetRequestReason::Demand,
                                   .overlay_grace = std::chrono::milliseconds{100},
                                   .show_overlay_immediately = false,
                                   .presentation_revision = snapshot.revision},
        now);
    m_impl->group->poll_on_owner(now);
    return gate_result(&*m_impl->group);
}

core::Diagnostics MandatoryAssetGate::take_text_icon_advisories_on_owner() noexcept
{
    return std::exchange(m_impl->text_icon_advisories, {});
}

MandatoryAssetGateResult
MandatoryAssetGate::poll_on_owner(MandatoryAssetRequestGroup::Clock::time_point now) noexcept
{
    if (!m_impl->deferred_videos.empty())
        return {.disposition = MandatoryAssetGateDisposition::Pending, .diagnostics = {}};
    if (!m_impl->group)
        return {};
    const auto current_generation = m_impl->assets.source_generation_on_owner();
    if (m_impl->dependency_generation != current_generation) {
        // A project namespace refresh can happen while a mandatory request group is still loading
        // (notably when editor focused-preview resources advance). Those request handles belong to
        // the retired generation and must never be promoted into the next world publication.
        const auto snapshot = m_impl->pending_snapshot;
        const auto predecessor = m_impl->cold_predecessor;
        rollback_candidate_on_owner();
#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
        const auto released_generation = m_impl->prefetch.active_generation_on_owner();
#endif
        m_impl->prefetch.clear_on_owner();
        m_impl->last_prefetch_plan.reset();
#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
        if (released_generation) {
            if (auto* sink = m_impl->assets.asset_profiler_sink_on_owner())
                sink->record_prefetch_generation_released(*released_generation);
        }
#endif
        auto rebuilt = m_impl->rebuild_index_on_owner(current_generation);
        if (!rebuilt) {
            return {.disposition = MandatoryAssetGateDisposition::Failed,
                    .diagnostics = {std::move(rebuilt).error()}};
        }
        if (!snapshot) {
            return {.disposition = MandatoryAssetGateDisposition::Failed,
                    .diagnostics = {group_diagnostic(
                        "assets.mandatory_snapshot_missing_after_generation_refresh",
                        "Mandatory asset generation changed without a retained presentation "
                        "snapshot")}};
        }
        return begin_on_owner(*snapshot, now, predecessor ? &*predecessor : nullptr);
    }
    m_impl->group->poll_on_owner(now);
    return gate_result(&*m_impl->group);
}

core::Result<void, core::Diagnostics> MandatoryAssetGate::include_audio_operation_on_owner(
    const core::AudioOperation& operation,
    MandatoryAssetRequestGroup::Clock::time_point now) noexcept
{
    const bool starts_playback = operation.action == core::compiled::AudioAction::Play ||
                                 operation.action == core::compiled::AudioAction::FadeIn;
    if (!starts_playback || operation.causality == core::compiled::AudioCausality::Disposable)
        return core::Result<void, core::Diagnostics>::success();
    if (!m_impl->group || !operation.asset)
        return core::Result<void, core::Diagnostics>::success();
    if (m_impl->package == nullptr) {
        return core::Result<void, core::Diagnostics>::failure(
            {group_diagnostic("assets.mandatory_audio_package_unbound",
                              "Causal audio preparation requires a bound compiled package")});
    }

    const auto* asset = m_impl->package->project().resolve_audio_asset(
        *operation.asset, operation.purpose, m_impl->active_locale, m_impl->voice_locale);
    if (asset == nullptr) {
        return core::Result<void, core::Diagnostics>::failure({group_diagnostic(
            "assets.mandatory_audio_asset_missing",
            "Causal audio operation references an unknown Asset: " + operation.asset->text())});
    }
    if (asset->kind != core::compiled::AssetKind::Audio) {
        return core::Result<void, core::Diagnostics>::failure({group_diagnostic(
            "assets.mandatory_audio_asset_kind_invalid",
            "Causal audio operation references a non-audio Asset: " + operation.asset->text())});
    }

    AudioAssetRequest request{.path = logical_project_path(asset->path),
                              .mode = AudioLoadMode::Auto,
                              .kind = audio_kind(operation.purpose)};
    StructuredAssetRequestDescriptor descriptor{
        .request = request,
        .cache_key = make_audio_cache_key(request, m_impl->assets.source_generation_on_owner())};
    const auto duplicate = std::find_if(
        m_impl->dependencies.requests.begin(), m_impl->dependencies.requests.end(),
        [&](const auto& current) { return current.cache_key == descriptor.cache_key; });
    if (duplicate != m_impl->dependencies.requests.end()) {
        m_impl->group->show_overlay_immediately_on_owner();
        return core::Result<void, core::Diagnostics>::success();
    }

    m_impl->dependencies.requests.push_back(std::move(descriptor));
    // Acquire replacement subscriptions before releasing the existing group, so shared
    // in-flight requests remain owned while the mandatory dependency set grows.
    m_impl->group = MandatoryAssetRequestGroup(
        m_impl->assets, m_impl->dependencies.requests,
        MandatoryAssetGroupOptions{.phase = core::LoadingPhase::LoadingRuntimeDemand,
                                   .reason = AssetRequestReason::Demand,
                                   .overlay_grace = std::chrono::milliseconds{100},
                                   .show_overlay_immediately = true,
                                   .presentation_revision = m_impl->snapshot_revision},
        now);
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<void, core::Diagnostics> MandatoryAssetGate::include_presentation_operation_on_owner(
    const core::PresentationOperation& operation,
    MandatoryAssetRequestGroup::Clock::time_point now) noexcept
{
    const auto* navigation = operation.get_if<core::RoomNavigationTransitionOperation>();
    const auto* play_video = operation.get_if<core::PlayVideoOperation>();
    const auto* stage_motion = operation.get_if<core::StageMotionOperation>();
    const auto stage_clips = stage_motion ? core::motion_track_clips(stage_motion->track)
                                          : std::vector<core::MotionModelClip>{};
    const bool transition_material = navigation && navigation->material;
    const core::MotionOperationTarget* target = nullptr;
    const core::AnimationMotionId* motion = nullptr;
    const core::MotionPlaybackPolicy* playback = nullptr;
    const core::FinitePresentationOperationCommon* common = nullptr;
    std::visit(
        [&](const auto& value) {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, core::PlayMotionOperation> ||
                          std::is_same_v<T, core::TransitionMotionOperation>) {
                target = &value.target;
                motion = &value.motion;
                playback = &value.playback;
                common = &value.common;
            }
        },
        operation.value);
    if (transition_material)
        common = &navigation->common;
    if (play_video)
        common = &play_video->common;
    if (!stage_clips.empty())
        common = &stage_motion->common;
    if (!target && !transition_material && !play_video && stage_clips.empty())
        return core::Result<void, core::Diagnostics>::success();
    if (m_impl->package == nullptr || !m_impl->collector || !m_impl->latest_snapshot) {
        return core::Result<void, core::Diagnostics>::failure(
            {group_diagnostic("assets.mandatory_motion_context_unavailable",
                              "Finite motion preparation requires a bound package and current "
                              "presentation snapshot")});
    }
    if (common == nullptr || m_impl->latest_snapshot->revision != common->revisions.target) {
        return core::Result<void, core::Diagnostics>::failure(
            {group_diagnostic("assets.mandatory_motion_revision_mismatch",
                              "Finite motion preparation requires the exact committed target "
                              "presentation revision")});
    }
    if (play_video) {
        const auto* resolved_asset =
            m_impl->package->project().resolve_asset(play_video->video, m_impl->active_locale);
        const core::AssetId physical = resolved_asset ? resolved_asset->id : play_video->video;
        const auto* prepared = m_impl->package->prepared_media().find_video(physical);
        const auto* placeholder = !prepared && m_impl->package->allow_deferred_videos()
                                      ? m_impl->package->find_placeholder_video(physical)
                                      : nullptr;
        if (!prepared && !placeholder) {
            if (m_impl->package->allow_deferred_videos()) {
                m_impl->candidate_video_operations.push_back(operation);
                m_impl->snapshot_revision = m_impl->latest_snapshot->revision;
                m_impl->pending_snapshot = *m_impl->latest_snapshot;
                if (std::ranges::find(m_impl->deferred_videos, physical) ==
                    m_impl->deferred_videos.end()) {
                    m_impl->deferred_videos.push_back(physical);
                }
                ++m_impl->deferred_video_wait_generation;
                return core::Result<void, core::Diagnostics>::success();
            }
            return core::Result<void, core::Diagnostics>::failure({group_diagnostic(
                "presentation.cinematic_playback_failed",
                "Prepared cinematic media is missing for Video Asset '" + physical.text() + "'.")});
        }
        m_impl->candidate_video_operations.push_back(operation);
        const auto resolved_motion = prepared
                                         ? core::resolve_prepared_video_motion(*prepared)
                                         : core::resolve_placeholder_video_motion(*placeholder);
        if (!resolved_motion || resolved_motion->frames.empty()) {
            return core::Result<void, core::Diagnostics>::failure({group_diagnostic(
                "presentation.cinematic_playback_failed",
                "Prepared cinematic video '" + physical.text() + "' has no valid samples.")});
        }
        if (!m_impl->group) {
            m_impl->dependencies =
                m_impl->collector->collect(m_impl->context_for(*m_impl->latest_snapshot));
            if (!m_impl->dependencies.diagnostics.empty())
                return core::Result<void, core::Diagnostics>::failure(
                    m_impl->dependencies.diagnostics);
            m_impl->snapshot_revision = m_impl->latest_snapshot->revision;
            m_impl->pending_snapshot = *m_impl->latest_snapshot;
        }
        const auto generation = m_impl->assets.source_generation_on_owner();
        const auto append_unique = [&](StructuredAssetRequestDescriptor descriptor) {
            const auto duplicate =
                std::ranges::find_if(m_impl->dependencies.requests, [&](const auto& current) {
                    return current.cache_key == descriptor.cache_key;
                });
            if (duplicate == m_impl->dependencies.requests.end())
                m_impl->dependencies.requests.push_back(std::move(descriptor));
        };
        const TextureAssetRequest video_request =
            placeholder
                ? TextureAssetRequest{.path = "", .sampler = MaterialTextureSampler::ClampLinear}
                : prepared_video_texture_request(*resolved_motion, 0);
        append_unique(StructuredAssetRequestDescriptor{
            .request = video_request,
            .cache_key = make_texture_cache_key(video_request, generation)});
        if (play_video->audio_source == core::compiled::CinematicAudioSource::External) {
            if (!play_video->audio_asset) {
                return core::Result<void, core::Diagnostics>::failure(
                    {group_diagnostic("presentation.cinematic_audio_failed",
                                      "External cinematic audio requires an Audio Asset.")});
            }
            const auto* resolved_audio = m_impl->package->project().resolve_audio_asset(
                *play_video->audio_asset, core::compiled::AudioPurpose::Voice,
                m_impl->active_locale, m_impl->voice_locale);
            if (!resolved_audio || resolved_audio->kind != core::compiled::AssetKind::Audio) {
                return core::Result<void, core::Diagnostics>::failure(
                    {group_diagnostic("presentation.cinematic_audio_failed",
                                      "External cinematic Audio Asset '" +
                                          play_video->audio_asset->text() + "' is unavailable.")});
            }
            const AudioAssetRequest audio_request{.path =
                                                      logical_project_path(resolved_audio->path),
                                                  .mode = AudioLoadMode::Stream,
                                                  .kind = AudioClipKind::Music};
            append_unique(StructuredAssetRequestDescriptor{
                .request = audio_request,
                .cache_key = make_audio_cache_key(audio_request, generation)});
        } else if (prepared && prepared->cinematic_audio) {
            const AudioAssetRequest audio_request{
                .path = logical_project_path(prepared->cinematic_audio->path),
                .mode = AudioLoadMode::Stream,
                .kind = AudioClipKind::Music};
            append_unique(StructuredAssetRequestDescriptor{
                .request = audio_request,
                .cache_key = make_audio_cache_key(audio_request, generation)});
        }
        m_impl->group = MandatoryAssetRequestGroup(
            m_impl->assets, m_impl->dependencies.requests,
            MandatoryAssetGroupOptions{.phase = core::LoadingPhase::LoadingRuntimeDemand,
                                       .reason = AssetRequestReason::Demand,
                                       .overlay_grace = std::chrono::milliseconds{100},
                                       .show_overlay_immediately = true,
                                       .presentation_revision = m_impl->snapshot_revision},
            now);
        m_impl->group->poll_on_owner(now);
        return core::Result<void, core::Diagnostics>::success();
    }

    auto operation_snapshot = *m_impl->latest_snapshot;
    // Resource demand for the finite operation is disposable. Modify a copy of
    // the authoritative mounted graph, never the published snapshot or its
    // legacy Room-resolution inputs.
    core::compiled::AnimationVisual* animation = nullptr;
    if (target && operation_snapshot.stages) {
        auto stages = std::make_shared<core::StageSnapshot>(*operation_snapshot.stages);
        animation = core::mounted_motion_visual(*stages, *target);
        operation_snapshot.stages = std::move(stages);
    }
    if (target && animation == nullptr) {
        return core::Result<void, core::Diagnostics>::failure(
            {group_diagnostic("assets.mandatory_motion_target_invalid",
                              "Finite motion target does not resolve to an Animation Visual")});
    }
    if (animation) {
        animation->motion = *motion;
        animation->playback = *playback;
    }
    auto context = m_impl->context_for(operation_snapshot);
    if (transition_material)
        context.transition_material = navigation->material;
    for (const auto& clip : stage_clips)
        context.motion_clip_assets.push_back(clip.asset);
    auto operation_dependencies = m_impl->collector->collect(context);
    if (!operation_dependencies.diagnostics.empty())
        return core::Result<void, core::Diagnostics>::failure(
            std::move(operation_dependencies.diagnostics));

    if (!operation_dependencies.deferred_videos.empty()) {
        m_impl->candidate_video_operations.push_back(operation);
        m_impl->snapshot_revision = m_impl->latest_snapshot->revision;
        m_impl->pending_snapshot = *m_impl->latest_snapshot;
        for (const auto& id : operation_dependencies.deferred_videos) {
            if (std::ranges::find(m_impl->deferred_videos, id) == m_impl->deferred_videos.end())
                m_impl->deferred_videos.push_back(id);
        }
        ++m_impl->deferred_video_wait_generation;
        return core::Result<void, core::Diagnostics>::success();
    }

    if (!m_impl->group) {
        m_impl->dependencies =
            m_impl->collector->collect(m_impl->context_for(*m_impl->latest_snapshot));
        if (!m_impl->dependencies.diagnostics.empty())
            return core::Result<void, core::Diagnostics>::failure(m_impl->dependencies.diagnostics);
        m_impl->snapshot_revision = m_impl->latest_snapshot->revision;
        m_impl->pending_snapshot = *m_impl->latest_snapshot;
    }
    for (auto& descriptor : operation_dependencies.requests) {
        const auto duplicate =
            std::ranges::find_if(m_impl->dependencies.requests, [&](const auto& current) {
                return current.cache_key == descriptor.cache_key;
            });
        if (duplicate == m_impl->dependencies.requests.end())
            m_impl->dependencies.requests.push_back(std::move(descriptor));
        else if (!descriptor.model_demands.empty())
            duplicate->model_demands.insert(duplicate->model_demands.end(),
                                            descriptor.model_demands.begin(),
                                            descriptor.model_demands.end());
    }

    // Keep existing subscriptions alive until the expanded group has acquired its own.
    m_impl->group = MandatoryAssetRequestGroup(
        m_impl->assets, m_impl->dependencies.requests,
        MandatoryAssetGroupOptions{.phase = core::LoadingPhase::LoadingRuntimeDemand,
                                   .reason = AssetRequestReason::Demand,
                                   .overlay_grace = std::chrono::milliseconds{100},
                                   .show_overlay_immediately = true,
                                   .presentation_revision = m_impl->snapshot_revision},
        now);
    m_impl->group->poll_on_owner(now);
    return core::Result<void, core::Diagnostics>::success();
}

core::Diagnostics MandatoryAssetGate::update_active_scene_prediction_on_owner(
    const runtime::ActiveScenePredictionRoot* root,
    const runtime::FlowPredictionContext& context) noexcept
{
    const bool root_matches = root != nullptr && m_impl->active_scene_root &&
                              same_scene_prediction_root(*m_impl->active_scene_root, *root) &&
                              !m_impl->active_dialogue_root && !m_impl->resident_root;
    const bool absence_matches = root == nullptr && m_impl->runtime_prediction_observed &&
                                 !m_impl->active_scene_root && !m_impl->active_dialogue_root &&
                                 !m_impl->resident_root;
    const bool context_changed = !same_prediction_context(m_impl->prediction_context, context);
    std::optional<PrefetchPlan> previous_plan;
    if (context_changed && (root_matches || absence_matches) && m_impl->package != nullptr &&
        m_impl->dependency_index)
        previous_plan = m_impl->speculative_plan();
    if (context_changed) {
        m_impl->prediction_context = context;
        m_impl->rebuild_detached_predictions();
        if (m_impl->latest_snapshot)
            m_impl->append_adjacent_room_predictions(*m_impl->latest_snapshot);
    }
    if (!context_changed && (root_matches || absence_matches))
        return {};

    std::optional<PrefetchPlan> computed_plan;
    bool prediction_computed = false;
    if (context_changed && root_matches && m_impl->package != nullptr) {
        m_impl->active_scene_prediction = m_impl->predict_useful(*root, context);
        prediction_computed = true;
        if (m_impl->dependency_index) {
            computed_plan = m_impl->speculative_plan();
            if (previous_plan && equivalent_prefetch_plans(*previous_plan, *computed_plan))
                return computed_plan->diagnostics;
        }
    } else if (context_changed && absence_matches && previous_plan) {
        computed_plan = m_impl->speculative_plan();
        if (equivalent_prefetch_plans(*previous_plan, *computed_plan))
            return computed_plan->diagnostics;
    }

    m_impl->runtime_prediction_observed = true;
    m_impl->resident_root.reset();
    m_impl->resident_prediction.reset();
    m_impl->active_dialogue_root.reset();
    m_impl->active_dialogue_prediction.reset();
    m_impl->active_scene_root =
        root != nullptr ? std::optional<runtime::ActiveScenePredictionRoot>{*root} : std::nullopt;
    if (!prediction_computed) {
        m_impl->active_scene_prediction.reset();
        if (root != nullptr && m_impl->package != nullptr)
            m_impl->active_scene_prediction = m_impl->predict_useful(*root, context);
    }

    core::Diagnostics diagnostics;
    if (m_impl->group || m_impl->transaction_active || m_impl->package == nullptr ||
        !m_impl->dependency_index) {
        if (m_impl->active_scene_prediction)
            diagnostics = m_impl->active_scene_prediction->diagnostics;
        return diagnostics;
    }

    auto plan = computed_plan ? std::move(*computed_plan) : m_impl->speculative_plan();
    diagnostics = plan.diagnostics;
    if (auto error = m_impl->reconcile_prefetch_on_owner(
            std::move(plan),
            m_impl->latest_snapshot
                ? std::optional<core::PresentationSnapshotRevision>{m_impl->latest_snapshot
                                                                        ->revision}
                : std::nullopt))
        diagnostics.push_back(std::move(*error));
    return diagnostics;
}

core::Diagnostics MandatoryAssetGate::update_active_dialogue_prediction_on_owner(
    const runtime::ActiveDialoguePredictionRoot* root,
    const runtime::FlowPredictionContext& context) noexcept
{
    const bool root_matches = root != nullptr && m_impl->active_dialogue_root &&
                              same_dialogue_prediction_root(*m_impl->active_dialogue_root, *root) &&
                              !m_impl->active_scene_root && !m_impl->resident_root;
    const bool absence_matches = root == nullptr && m_impl->runtime_prediction_observed &&
                                 !m_impl->active_scene_root && !m_impl->active_dialogue_root &&
                                 !m_impl->resident_root;
    const bool context_changed = !same_prediction_context(m_impl->prediction_context, context);
    std::optional<PrefetchPlan> previous_plan;
    if (context_changed && (root_matches || absence_matches) && m_impl->package != nullptr &&
        m_impl->dependency_index)
        previous_plan = m_impl->speculative_plan();
    if (context_changed) {
        m_impl->prediction_context = context;
        m_impl->rebuild_detached_predictions();
        if (m_impl->latest_snapshot)
            m_impl->append_adjacent_room_predictions(*m_impl->latest_snapshot);
    }
    if (!context_changed && (root_matches || absence_matches))
        return {};

    std::optional<PrefetchPlan> computed_plan;
    bool prediction_computed = false;
    if (context_changed && root_matches && m_impl->package != nullptr) {
        m_impl->active_dialogue_prediction = m_impl->predict_useful(*root, context);
        prediction_computed = true;
        if (m_impl->dependency_index) {
            computed_plan = m_impl->speculative_plan();
            if (previous_plan && equivalent_prefetch_plans(*previous_plan, *computed_plan))
                return computed_plan->diagnostics;
        }
    } else if (context_changed && absence_matches && previous_plan) {
        computed_plan = m_impl->speculative_plan();
        if (equivalent_prefetch_plans(*previous_plan, *computed_plan))
            return computed_plan->diagnostics;
    }

    m_impl->runtime_prediction_observed = true;
    m_impl->resident_root.reset();
    m_impl->resident_prediction.reset();
    m_impl->active_scene_root.reset();
    m_impl->active_scene_prediction.reset();
    m_impl->active_dialogue_root = root != nullptr
                                       ? std::optional<runtime::ActiveDialoguePredictionRoot>{*root}
                                       : std::nullopt;
    if (!prediction_computed) {
        m_impl->active_dialogue_prediction.reset();
        if (root != nullptr && m_impl->package != nullptr)
            m_impl->active_dialogue_prediction = m_impl->predict_useful(*root, context);
    }

    core::Diagnostics diagnostics;
    if (m_impl->group || m_impl->transaction_active || m_impl->package == nullptr ||
        !m_impl->dependency_index) {
        if (m_impl->active_dialogue_prediction)
            diagnostics = m_impl->active_dialogue_prediction->diagnostics;
        return diagnostics;
    }

    auto plan = computed_plan ? std::move(*computed_plan) : m_impl->speculative_plan();
    diagnostics = plan.diagnostics;
    if (auto error = m_impl->reconcile_prefetch_on_owner(
            std::move(plan),
            m_impl->latest_snapshot
                ? std::optional<core::PresentationSnapshotRevision>{m_impl->latest_snapshot
                                                                        ->revision}
                : std::nullopt))
        diagnostics.push_back(std::move(*error));
    return diagnostics;
}

core::Diagnostics MandatoryAssetGate::update_resident_room_prediction_on_owner(
    const runtime::ResidentRoomPredictionRoot* root,
    const runtime::FlowPredictionContext& context) noexcept
{
    const bool root_matches = root != nullptr && m_impl->resident_root &&
                              *m_impl->resident_root == *root && !m_impl->active_scene_root &&
                              !m_impl->active_dialogue_root;
    const bool absence_matches = root == nullptr && !m_impl->resident_root &&
                                 !m_impl->active_scene_root && !m_impl->active_dialogue_root;
    const bool context_changed = !same_prediction_context(m_impl->prediction_context, context);
    std::optional<PrefetchPlan> previous_plan;
    if (context_changed && (root_matches || absence_matches) && m_impl->package != nullptr &&
        m_impl->dependency_index)
        previous_plan = m_impl->speculative_plan();
    if (context_changed) {
        m_impl->prediction_context = context;
        m_impl->rebuild_detached_predictions();
        if (m_impl->latest_snapshot)
            m_impl->append_adjacent_room_predictions(*m_impl->latest_snapshot);
    }
    if (!context_changed && (root_matches || absence_matches))
        return {};

    std::optional<PrefetchPlan> computed_plan;
    bool prediction_computed = false;
    if (context_changed && root_matches && m_impl->package != nullptr) {
        m_impl->resident_prediction = m_impl->predict_useful(*root, context);
        prediction_computed = true;
        if (m_impl->dependency_index) {
            computed_plan = m_impl->speculative_plan();
            if (previous_plan && equivalent_prefetch_plans(*previous_plan, *computed_plan))
                return computed_plan->diagnostics;
        }
    } else if (context_changed && absence_matches && previous_plan) {
        computed_plan = m_impl->speculative_plan();
        if (equivalent_prefetch_plans(*previous_plan, *computed_plan))
            return computed_plan->diagnostics;
    }

    if (!m_impl->runtime_prediction_observed)
        computed_plan.reset();
    m_impl->runtime_prediction_observed = true;
    m_impl->active_scene_root.reset();
    m_impl->active_scene_prediction.reset();
    m_impl->active_dialogue_root.reset();
    m_impl->active_dialogue_prediction.reset();
    m_impl->resident_root =
        root != nullptr ? std::optional<runtime::ResidentRoomPredictionRoot>{*root} : std::nullopt;
    if (!prediction_computed) {
        m_impl->resident_prediction.reset();
        if (root != nullptr && m_impl->package != nullptr)
            m_impl->resident_prediction = m_impl->predict_useful(*root, context);
    }

    core::Diagnostics diagnostics;
    if (m_impl->group || m_impl->transaction_active || m_impl->package == nullptr ||
        !m_impl->dependency_index) {
        if (m_impl->resident_prediction)
            diagnostics = m_impl->resident_prediction->diagnostics;
        return diagnostics;
    }

    auto plan = computed_plan ? std::move(*computed_plan) : m_impl->speculative_plan();
    diagnostics = plan.diagnostics;
    if (auto error = m_impl->reconcile_prefetch_on_owner(
            std::move(plan),
            m_impl->latest_snapshot
                ? std::optional<core::PresentationSnapshotRevision>{m_impl->latest_snapshot
                                                                        ->revision}
                : std::nullopt))
        diagnostics.push_back(std::move(*error));
    return diagnostics;
}

std::optional<RuntimeMandatoryPublicationTransaction>
MandatoryAssetGate::take_ready_transaction_on_owner() noexcept
{
    if (!m_impl->deferred_videos.empty() || !m_impl->group || m_impl->transaction_active)
        return std::nullopt;
    auto leases = m_impl->group->take_ready_leases_on_owner();
    if (!leases)
        return std::nullopt;
    auto transaction = m_impl->publication.begin_transaction_on_owner(
        std::move(*leases), m_impl->dependency_generation);
    m_impl->transaction_active = true;
    return RuntimeMandatoryPublicationTransaction(*this, std::move(transaction));
}

core::DiagnosticResult<void>
MandatoryAssetGate::validate_spatial_residency_on_owner(bool retain_predecessor) const
{
    using Result = core::DiagnosticResult<void>;
    // The publication transaction checks source generation and reports stale candidates.
    if (!m_impl->collector || !m_impl->pending_snapshot ||
        m_impl->dependency_generation != m_impl->assets.source_generation_on_owner())
        return Result::success();
    const auto* predecessor = retain_predecessor ? m_impl->published_stages.get() : nullptr;
    if (m_impl->cold_predecessor)
        predecessor = m_impl->cold_predecessor->stages.get();
    const auto residency = m_impl->collector->collect_spatial_residency(
        m_impl->pending_snapshot->stages.get(), predecessor);
    if (!residency.diagnostics.empty())
        return Result::failure(residency.diagnostics.front());
    for (const auto& request : residency.requests)
        if (!m_impl->assets.covers_runtime_publication_lease_on_owner(request.cache_key,
                                                                      retain_predecessor))
            return Result::failure(
                {.code = "assets.spatial_residency_missing",
                 .message = "Stage publication is missing a prepared resource lease",
                 .source_path = request.cache_key.stable_identity});
    return Result::success();
}

void MandatoryAssetGate::commit_ready_transaction_on_owner() noexcept
{
    if (!m_impl->transaction_active)
        return;
    m_impl->transaction_active = false;
    m_impl->published_stages =
        m_impl->pending_snapshot ? m_impl->pending_snapshot->stages : nullptr;
    (void)m_impl->reconcile_prefetch_on_owner(m_impl->speculative_plan(),
                                              m_impl->snapshot_revision);
    m_impl->group.reset();
    m_impl->snapshot_revision.reset();
    m_impl->pending_snapshot.reset();
    m_impl->cold_predecessor.reset();
}

void MandatoryAssetGate::abandon_ready_transaction_on_owner() noexcept
{
    if (m_impl == nullptr)
        return;
    m_impl->transaction_active = false;
    if (m_impl->group)
        m_impl->group->cancel_on_owner();
    m_impl->group.reset();
    m_impl->snapshot_revision.reset();
    m_impl->pending_snapshot.reset();
    m_impl->cold_predecessor.reset();
}

void MandatoryAssetGate::release_previous_publication_on_owner() noexcept
{
    m_impl->publication.release_predecessor_on_owner();
}

void MandatoryAssetGate::rollback_candidate_on_owner() noexcept
{
    if (m_impl == nullptr)
        return;
    if (m_impl->group)
        m_impl->group->cancel_on_owner();
    m_impl->publication.rollback_candidate_on_owner();
    m_impl->transaction_active = false;
    m_impl->group.reset();
    m_impl->snapshot_revision.reset();
    m_impl->pending_snapshot.reset();
    m_impl->cold_predecessor.reset();
    m_impl->candidate_video_operations.clear();
    if (!m_impl->deferred_videos.empty()) {
        m_impl->deferred_videos.clear();
        ++m_impl->deferred_video_wait_generation;
    }
}

void MandatoryAssetGate::cancel_on_owner() noexcept { rollback_candidate_on_owner(); }

void MandatoryAssetGate::show_overlay_immediately_on_owner() noexcept
{
    if (m_impl->group)
        m_impl->group->show_overlay_immediately_on_owner();
}

bool MandatoryAssetGate::active_on_owner() const noexcept
{
    return m_impl->group.has_value() || !m_impl->deferred_videos.empty();
}

bool MandatoryAssetGate::failed_on_owner() const noexcept
{
    return m_impl->group && m_impl->group->state_on_owner() == MandatoryAssetGroupState::Failed;
}

bool MandatoryAssetGate::overlay_visible_on_owner(
    MandatoryAssetRequestGroup::Clock::time_point now) const noexcept
{
    return !m_impl->deferred_videos.empty() ||
           (m_impl->group && m_impl->group->overlay_visible_on_owner(now));
}

const core::LoadingProgress* MandatoryAssetGate::progress_on_owner() const noexcept
{
    return m_impl->group ? &m_impl->group->progress_on_owner() : nullptr;
}

std::optional<PrefetchGenerationId>
MandatoryAssetGate::active_prefetch_generation_on_owner() const noexcept
{
    return m_impl->prefetch.active_generation_on_owner();
}

const std::vector<core::AssetId>& MandatoryAssetGate::deferred_videos_on_owner() const noexcept
{
    return m_impl->deferred_videos;
}

std::uint64_t MandatoryAssetGate::deferred_video_wait_generation_on_owner() const noexcept
{
    return m_impl->deferred_video_wait_generation;
}

core::DiagnosticResult<void> MandatoryAssetGate::notify_prepared_video_installed_on_owner(
    const core::AssetId& asset_id, MandatoryAssetRequestGroup::Clock::time_point now) noexcept
{
    auto rebuilt = m_impl->rebuild_index_on_owner(m_impl->assets.source_generation_on_owner(),
                                                  /*invalidate_spatial=*/false);
    if (!rebuilt)
        return rebuilt;
    std::erase(m_impl->deferred_videos, asset_id);
    if (m_impl->deferred_videos.empty() && m_impl->pending_snapshot) {
        const auto snapshot = *m_impl->pending_snapshot;
        const auto predecessor = m_impl->cold_predecessor;
        const auto pending_video_ops = std::exchange(m_impl->candidate_video_operations, {});
        m_impl->pending_snapshot.reset();
        m_impl->snapshot_revision.reset();
        m_impl->cold_predecessor.reset();
        auto started = begin_on_owner(snapshot, now, predecessor ? &*predecessor : nullptr);
        if (started.disposition == MandatoryAssetGateDisposition::Failed &&
            !started.diagnostics.empty())
            return core::DiagnosticResult<void>::failure(started.diagnostics.front());
        for (const auto& pending_video_op : pending_video_ops) {
            auto included = include_presentation_operation_on_owner(pending_video_op, now);
            if (!included && !included.error().empty())
                return core::DiagnosticResult<void>::failure(included.error().front());
        }
    }
    return core::DiagnosticResult<void>::success();
}

core::DiagnosticResult<void> MandatoryAssetGate::notify_placeholder_video_installed_on_owner(
    const core::AssetId& asset_id, MandatoryAssetRequestGroup::Clock::time_point now) noexcept
{
    return notify_prepared_video_installed_on_owner(asset_id, now);
}

} // namespace noveltea::assets
