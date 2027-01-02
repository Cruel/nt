#include "noveltea/presentation/runtime_layout_manager.hpp"

#include <algorithm>
#include <limits>
#include <optional>
#include <utility>

namespace noveltea::presentation {
namespace {

constexpr const char* kBuiltinTitleLayoutId = "builtin-title";
constexpr const char* kBuiltinGameHudLayoutId = "builtin-runtime-game";
constexpr const char* kBuiltinPauseMenuLayoutId = "builtin-pause-menu";
constexpr const char* kBuiltinSaveMenuLayoutId = "builtin-save-menu";
constexpr const char* kBuiltinLoadMenuLayoutId = "builtin-load-menu";
constexpr const char* kBuiltinSettingsMenuLayoutId = "builtin-settings-menu";
constexpr const char* kBuiltinTextLogLayoutId = "builtin-text-log";
constexpr const char* kBuiltinModalLayoutId = "builtin-modal";
constexpr const char* kBuiltinCommandBuilderLayoutId = "builtin-command-builder";
constexpr const char* kBuiltinSceneTextLayoutId = "builtin-scene-text";
constexpr const char* kBuiltinSceneChoiceLayoutId = "builtin-scene-choice";
constexpr const char* kBuiltinDialogueLayoutId = "builtin-dialogue";
constexpr const char* kBuiltinLicensesLayoutId = "builtin-licenses";
constexpr const char* kBuiltinInventoryLayoutId = "builtin-inventory";
constexpr const char* kBuiltinVerbMenuLayoutId = "builtin-verb-menu";

core::Diagnostics failure(std::string code, std::string message)
{
    return core::Diagnostics{
        core::Diagnostic{.code = std::move(code), .message = std::move(message)}};
}

bool looks_like_asset_path(const std::string& layout_id)
{
    return layout_id.find(":/") != std::string::npos || layout_id.find('|') != std::string::npos ||
           (layout_id.size() >= 4 && layout_id.substr(layout_id.size() - 4) == ".rml");
}

std::string layout_asset_path(const std::string& layout_id)
{
    return looks_like_asset_path(layout_id) ? layout_id : "project:/layouts/" + layout_id + ".rml";
}

std::optional<core::compiled::SystemLayoutRole>
system_role_for_builtin(RuntimeLayoutBuiltinDocument document) noexcept
{
    switch (document) {
    case RuntimeLayoutBuiltinDocument::Title:
        return core::compiled::SystemLayoutRole::Title;
    case RuntimeLayoutBuiltinDocument::GameHud:
        return core::compiled::SystemLayoutRole::GameHud;
    case RuntimeLayoutBuiltinDocument::PauseMenu:
        return core::compiled::SystemLayoutRole::PauseMenu;
    case RuntimeLayoutBuiltinDocument::SaveMenu:
        return core::compiled::SystemLayoutRole::SaveMenu;
    case RuntimeLayoutBuiltinDocument::LoadMenu:
        return core::compiled::SystemLayoutRole::LoadMenu;
    case RuntimeLayoutBuiltinDocument::SettingsMenu:
        return core::compiled::SystemLayoutRole::SettingsMenu;
    case RuntimeLayoutBuiltinDocument::TextLog:
        return core::compiled::SystemLayoutRole::TextLog;
    case RuntimeLayoutBuiltinDocument::Modal:
        return core::compiled::SystemLayoutRole::Modal;
    case RuntimeLayoutBuiltinDocument::CommandBuilder:
        return core::compiled::SystemLayoutRole::CommandBuilder;
    case RuntimeLayoutBuiltinDocument::SceneText:
        return core::compiled::SystemLayoutRole::SceneText;
    case RuntimeLayoutBuiltinDocument::SceneChoice:
        return core::compiled::SystemLayoutRole::SceneChoice;
    case RuntimeLayoutBuiltinDocument::Dialogue:
        return core::compiled::SystemLayoutRole::Dialogue;
    case RuntimeLayoutBuiltinDocument::Licenses:
        return core::compiled::SystemLayoutRole::Licenses;
    case RuntimeLayoutBuiltinDocument::Inventory:
    case RuntimeLayoutBuiltinDocument::VerbMenu:
        return std::nullopt;
    case RuntimeLayoutBuiltinDocument::None:
        return std::nullopt;
    }
    return std::nullopt;
}

void apply_builtin_defaults(RuntimeLayoutMountRequest& request,
                            RuntimeLayoutBuiltinDocument document)
{
    if (!request.system_role)
        request.system_role = system_role_for_builtin(document);
    switch (document) {
    case RuntimeLayoutBuiltinDocument::Title:
        request.layout_id = kBuiltinTitleLayoutId;
        request.owner = core::MountedLayoutOwner::Shell;
        request.policy = {.plane = core::PresentationPlane::MenuOverlay,
                          .clock = core::LayoutClockDomain::UnscaledPresentation,
                          .input = core::LayoutInputMode::Modal,
                          .gameplay_pause = core::GameplayPausePolicy::PauseWhileVisible,
                          .visibility = core::LayoutVisibility::Visible,
                          .escape_dismissal = core::EscapeDismissalPolicy::Ignore,
                          .entrance_operation = std::nullopt,
                          .exit_operation = std::nullopt};
        break;
    case RuntimeLayoutBuiltinDocument::Licenses:
        request.layout_id = kBuiltinLicensesLayoutId;
        request.owner = core::MountedLayoutOwner::Shell;
        request.policy = {.plane = core::PresentationPlane::MenuOverlay,
                          .local_order = 210,
                          .clock = core::LayoutClockDomain::UnscaledPresentation,
                          .input = core::LayoutInputMode::Modal,
                          .gameplay_pause = core::GameplayPausePolicy::PauseWhileVisible,
                          .visibility = core::LayoutVisibility::Visible,
                          .escape_dismissal = core::EscapeDismissalPolicy::Dismiss,
                          .entrance_operation = std::nullopt,
                          .exit_operation = std::nullopt};
        break;
    case RuntimeLayoutBuiltinDocument::GameHud:
        request.layout_id = kBuiltinGameHudLayoutId;
        request.owner = core::MountedLayoutOwner::Gameplay;
        request.policy = {.plane = core::PresentationPlane::GameUi,
                          .clock = core::LayoutClockDomain::Gameplay,
                          .input = core::LayoutInputMode::Normal,
                          .gameplay_pause = core::GameplayPausePolicy::Continue,
                          .visibility = core::LayoutVisibility::Visible,
                          .escape_dismissal = core::EscapeDismissalPolicy::Ignore,
                          .entrance_operation = std::nullopt,
                          .exit_operation = std::nullopt};
        break;
    case RuntimeLayoutBuiltinDocument::PauseMenu:
        request.layout_id = kBuiltinPauseMenuLayoutId;
        request.owner = core::MountedLayoutOwner::Shell;
        request.policy = {.plane = core::PresentationPlane::MenuOverlay,
                          .clock = core::LayoutClockDomain::UnscaledPresentation,
                          .input = core::LayoutInputMode::Modal,
                          .gameplay_pause = core::GameplayPausePolicy::PauseWhileVisible,
                          .visibility = core::LayoutVisibility::Visible,
                          .escape_dismissal = core::EscapeDismissalPolicy::Dismiss,
                          .entrance_operation = std::nullopt,
                          .exit_operation = std::nullopt};
        break;
    case RuntimeLayoutBuiltinDocument::SaveMenu:
        request.layout_id = kBuiltinSaveMenuLayoutId;
        request.owner = core::MountedLayoutOwner::Shell;
        request.policy = {.plane = core::PresentationPlane::MenuOverlay,
                          .local_order = 220,
                          .clock = core::LayoutClockDomain::UnscaledPresentation,
                          .input = core::LayoutInputMode::Modal,
                          .gameplay_pause = core::GameplayPausePolicy::PauseWhileVisible,
                          .visibility = core::LayoutVisibility::Visible,
                          .escape_dismissal = core::EscapeDismissalPolicy::Dismiss,
                          .entrance_operation = std::nullopt,
                          .exit_operation = std::nullopt};
        break;
    case RuntimeLayoutBuiltinDocument::LoadMenu:
        request.layout_id = kBuiltinLoadMenuLayoutId;
        request.owner = core::MountedLayoutOwner::Shell;
        request.policy = {.plane = core::PresentationPlane::MenuOverlay,
                          .local_order = 220,
                          .clock = core::LayoutClockDomain::UnscaledPresentation,
                          .input = core::LayoutInputMode::Modal,
                          .gameplay_pause = core::GameplayPausePolicy::PauseWhileVisible,
                          .visibility = core::LayoutVisibility::Visible,
                          .escape_dismissal = core::EscapeDismissalPolicy::Dismiss,
                          .entrance_operation = std::nullopt,
                          .exit_operation = std::nullopt};
        break;
    case RuntimeLayoutBuiltinDocument::SettingsMenu:
        request.layout_id = kBuiltinSettingsMenuLayoutId;
        request.owner = core::MountedLayoutOwner::Shell;
        request.policy = {.plane = core::PresentationPlane::MenuOverlay,
                          .local_order = 200,
                          .clock = core::LayoutClockDomain::UnscaledPresentation,
                          .input = core::LayoutInputMode::Modal,
                          .gameplay_pause = core::GameplayPausePolicy::PauseWhileVisible,
                          .visibility = core::LayoutVisibility::Visible,
                          .escape_dismissal = core::EscapeDismissalPolicy::Dismiss,
                          .entrance_operation = std::nullopt,
                          .exit_operation = std::nullopt};
        break;
    case RuntimeLayoutBuiltinDocument::TextLog:
        request.layout_id = kBuiltinTextLogLayoutId;
        request.owner = core::MountedLayoutOwner::Shell;
        request.policy = {.plane = core::PresentationPlane::MenuOverlay,
                          .local_order = 180,
                          .clock = core::LayoutClockDomain::UnscaledPresentation,
                          .input = core::LayoutInputMode::BlockGameplay,
                          .gameplay_pause = core::GameplayPausePolicy::Continue,
                          .visibility = core::LayoutVisibility::Visible,
                          .escape_dismissal = core::EscapeDismissalPolicy::Dismiss,
                          .entrance_operation = std::nullopt,
                          .exit_operation = std::nullopt};
        break;
    case RuntimeLayoutBuiltinDocument::Modal:
        request.layout_id = kBuiltinModalLayoutId;
        request.owner = core::MountedLayoutOwner::Shell;
        request.policy = {.plane = core::PresentationPlane::Modal,
                          .clock = core::LayoutClockDomain::UnscaledPresentation,
                          .input = core::LayoutInputMode::Modal,
                          .gameplay_pause = core::GameplayPausePolicy::PauseWhileVisible,
                          .visibility = core::LayoutVisibility::Visible,
                          .escape_dismissal = core::EscapeDismissalPolicy::Dismiss,
                          .entrance_operation = std::nullopt,
                          .exit_operation = std::nullopt};
        break;
    case RuntimeLayoutBuiltinDocument::CommandBuilder:
        request.layout_id = kBuiltinCommandBuilderLayoutId;
        request.owner = core::MountedLayoutOwner::Gameplay;
        request.policy = {.plane = core::PresentationPlane::GameUi,
                          .local_order = 20,
                          .clock = core::LayoutClockDomain::Gameplay,
                          .input = core::LayoutInputMode::Normal,
                          .gameplay_pause = core::GameplayPausePolicy::Continue,
                          .visibility = core::LayoutVisibility::Visible,
                          .escape_dismissal = core::EscapeDismissalPolicy::Ignore,
                          .entrance_operation = std::nullopt,
                          .exit_operation = std::nullopt};
        break;
    case RuntimeLayoutBuiltinDocument::SceneText:
        request.layout_id = kBuiltinSceneTextLayoutId;
        request.owner = core::MountedLayoutOwner::Gameplay;
        request.policy = {.plane = core::PresentationPlane::GameUi,
                          .local_order = 30,
                          .clock = core::LayoutClockDomain::Gameplay,
                          .input = core::LayoutInputMode::Normal,
                          .gameplay_pause = core::GameplayPausePolicy::Continue,
                          .visibility = core::LayoutVisibility::Visible,
                          .escape_dismissal = core::EscapeDismissalPolicy::Ignore,
                          .entrance_operation = std::nullopt,
                          .exit_operation = std::nullopt};
        break;
    case RuntimeLayoutBuiltinDocument::SceneChoice:
        request.layout_id = kBuiltinSceneChoiceLayoutId;
        request.owner = core::MountedLayoutOwner::Gameplay;
        request.policy = {.plane = core::PresentationPlane::GameUi,
                          .local_order = 40,
                          .clock = core::LayoutClockDomain::Gameplay,
                          .input = core::LayoutInputMode::Normal,
                          .gameplay_pause = core::GameplayPausePolicy::Continue,
                          .visibility = core::LayoutVisibility::Visible,
                          .escape_dismissal = core::EscapeDismissalPolicy::Ignore,
                          .entrance_operation = std::nullopt,
                          .exit_operation = std::nullopt};
        break;
    case RuntimeLayoutBuiltinDocument::Dialogue:
        request.layout_id = kBuiltinDialogueLayoutId;
        request.owner = core::MountedLayoutOwner::Gameplay;
        request.policy = {.plane = core::PresentationPlane::GameUi,
                          .local_order = 25,
                          .clock = core::LayoutClockDomain::Gameplay,
                          .input = core::LayoutInputMode::Normal,
                          .gameplay_pause = core::GameplayPausePolicy::Continue,
                          .visibility = core::LayoutVisibility::Visible,
                          .escape_dismissal = core::EscapeDismissalPolicy::Ignore,
                          .entrance_operation = std::nullopt,
                          .exit_operation = std::nullopt};
        break;
    case RuntimeLayoutBuiltinDocument::Inventory:
        request.layout_id = kBuiltinInventoryLayoutId;
        request.owner = core::MountedLayoutOwner::Gameplay;
        request.policy = {.plane = core::PresentationPlane::GameUi,
                          .clock = core::LayoutClockDomain::Gameplay,
                          .input = core::LayoutInputMode::Normal,
                          .gameplay_pause = core::GameplayPausePolicy::Continue,
                          .visibility = core::LayoutVisibility::Visible,
                          .escape_dismissal = core::EscapeDismissalPolicy::Ignore,
                          .entrance_operation = std::nullopt,
                          .exit_operation = std::nullopt};
        break;
    case RuntimeLayoutBuiltinDocument::VerbMenu:
        request.layout_id = kBuiltinVerbMenuLayoutId;
        request.owner = core::MountedLayoutOwner::Gameplay;
        request.policy = {.plane = core::PresentationPlane::GameUi,
                          .local_order = 50,
                          .clock = core::LayoutClockDomain::Gameplay,
                          .input = core::LayoutInputMode::Normal,
                          .gameplay_pause = core::GameplayPausePolicy::Continue,
                          .visibility = core::LayoutVisibility::Visible,
                          .escape_dismissal = core::EscapeDismissalPolicy::Dismiss,
                          .entrance_operation = std::nullopt,
                          .exit_operation = std::nullopt};
        break;
    case RuntimeLayoutBuiltinDocument::None:
        break;
    }
}

bool ordered_before(const RuntimeMountedLayout& lhs, const RuntimeMountedLayout& rhs)
{
    if (lhs.mounted.policy.plane != rhs.mounted.policy.plane)
        return lhs.mounted.policy.plane < rhs.mounted.policy.plane;
    if (lhs.mounted.policy.local_order != rhs.mounted.policy.local_order)
        return lhs.mounted.policy.local_order < rhs.mounted.policy.local_order;
    return lhs.mounted.instance < rhs.mounted.instance;
}

int input_strength(core::LayoutInputMode mode) { return static_cast<int>(mode); }

// Stage-attached Layout Surfaces keep their own policies, and Shell and DevTools stay above an
// Activity. Everything else a Session shows is ambient.
LayoutModalSuppression modal_suppression(const RuntimeMountedLayout& layout,
                                         const RuntimeLayoutManager::ModalActivity& modal) noexcept
{
    if (!modal.handle || layout.activity_bounds ||
        layout.mounted.owner != core::MountedLayoutOwner::Gameplay ||
        layout.mounted.policy.plane == core::PresentationPlane::Debug ||
        layout.composition_group == core::PresentationCompositionGroup::LayoutSurface)
        return LayoutModalSuppression::None;
    return modal.revealed && layout.mounted.policy.during_modal_activity ==
                                 core::LayoutDuringModalActivity::Hide
               ? LayoutModalSuppression::Hidden
               : LayoutModalSuppression::DisplayOnly;
}

} // namespace

RuntimeLayoutManager::RuntimeLayoutManager(std::uint64_t maximum_instance_id) noexcept
    : m_maximum_instance_id(maximum_instance_id)
{
}

RuntimeLayoutManager::~RuntimeLayoutManager() = default;

void RuntimeLayoutManager::bind_document_host(RuntimeLayoutDocumentHost* host) noexcept
{
    m_host = host;
}

RuntimeLayoutManager::MountResult
RuntimeLayoutManager::PublicationDraft::mount(RuntimeLayoutMountRequest request)
{
    const auto requested_visibility = request.policy.visibility;
    if (const auto* builtin = std::get_if<RuntimeLayoutBuiltinSource>(&request.source);
        builtin && builtin->document != RuntimeLayoutBuiltinDocument::None) {
        if (!request.system_role)
            request.system_role = system_role_for_builtin(builtin->document);
        if (request.layout_id.empty()) {
            apply_builtin_defaults(request, builtin->document);
            request.policy.visibility = requested_visibility;
        }
    }

    auto layout = core::LayoutId::create(request.layout_id);
    if (!layout)
        return MountResult::failure(layout.error());
    if (m_next_instance_id == 0 || m_next_instance_id > m_maximum_instance_id)
        return MountResult::failure(
            failure("layout.instance_exhausted", "Mounted Layout instance identity is exhausted"));

    const auto instance = core::MountedLayoutInstanceId::from_number(m_next_instance_id);
    m_candidate.push_back(RuntimeMountedLayout{
        .mounted = {.instance = instance,
                    .layout = *layout.value_if(),
                    .owner = request.owner,
                    .policy = std::move(request.policy),
                    .scale_overrides = std::move(request.scale_overrides)},
        .source = std::move(request.source),
        .system_role = request.system_role,
        .semantic_owner = std::move(request.semantic_owner),
        .semantic_key = std::move(request.semantic_key),
        .occurrence = request.occurrence,
        .inputs = std::move(request.inputs),
        .connected_signals = std::move(request.connected_signals),
        .state_shape = std::move(request.state_shape),
        .state_values = std::move(request.state_values),
        .material_parameters = std::move(request.material_parameters),
        .material_textures = std::move(request.material_textures),
        .material_camera_zoom = request.material_camera_zoom,
        .trigger_context = std::move(request.trigger_context),
        .composition_group = request.composition_group,
        .publication_revision = request.publication_revision,
        .room_geometry = std::move(request.room_geometry),
        .hud_values = std::move(request.hud_values),
        .activity_bounds = request.activity_bounds,
        .surface_size = request.surface_size,
    });
    m_next_instance_id = m_next_instance_id == std::numeric_limits<std::uint64_t>::max()
                             ? 0
                             : m_next_instance_id + 1;
    m_changed = true;
    return MountResult::success(instance);
}

RuntimeLayoutManager::UpdateResult
RuntimeLayoutManager::PublicationDraft::update(core::MountedLayoutInstanceId id,
                                               RuntimeLayoutMountRequest request)
{
    const auto requested_visibility = request.policy.visibility;
    if (const auto* builtin = std::get_if<RuntimeLayoutBuiltinSource>(&request.source);
        builtin && builtin->document != RuntimeLayoutBuiltinDocument::None) {
        if (!request.system_role)
            request.system_role = system_role_for_builtin(builtin->document);
        if (request.layout_id.empty()) {
            apply_builtin_defaults(request, builtin->document);
            request.policy.visibility = requested_visibility;
        }
    }

    auto layout = core::LayoutId::create(request.layout_id);
    if (!layout)
        return UpdateResult::failure(layout.error());

    const auto it = std::find_if(m_candidate.begin(), m_candidate.end(),
                                 [id](const auto& value) { return value.mounted.instance == id; });
    if (it == m_candidate.end())
        return UpdateResult::failure(
            failure("layout.instance_missing", "Mounted Layout instance does not exist"));

    *it = RuntimeMountedLayout{
        .mounted = {.instance = id,
                    .layout = *layout.value_if(),
                    .owner = request.owner,
                    .policy = std::move(request.policy),
                    .scale_overrides = std::move(request.scale_overrides)},
        .source = std::move(request.source),
        .system_role = request.system_role,
        .semantic_owner = std::move(request.semantic_owner),
        .semantic_key = std::move(request.semantic_key),
        .occurrence = request.occurrence,
        .inputs = std::move(request.inputs),
        .connected_signals = std::move(request.connected_signals),
        .state_shape = std::move(request.state_shape),
        .state_values = std::move(request.state_values),
        .material_parameters = std::move(request.material_parameters),
        .material_textures = std::move(request.material_textures),
        .material_camera_zoom = request.material_camera_zoom,
        .trigger_context = std::move(request.trigger_context),
        .composition_group = request.composition_group,
        .publication_revision = request.publication_revision,
        .room_geometry = std::move(request.room_geometry),
        .hud_values = std::move(request.hud_values),
        .activity_bounds = request.activity_bounds,
        .surface_size = request.surface_size,
    };
    m_changed = true;
    return UpdateResult::success();
}

void RuntimeLayoutManager::PublicationDraft::set_dialogue_document_state(bool visible,
                                                                         bool foreground) noexcept
{
    foreground = visible && foreground;
    m_changed |= m_dialogue_visible != visible || m_dialogue_foreground != foreground;
    m_dialogue_visible = visible;
    m_dialogue_foreground = foreground;
}

void RuntimeLayoutManager::PublicationDraft::set_modal_activity(
    std::optional<core::StageActivityFlowBlockerHandle> activity) noexcept
{
    if (m_modal.handle == activity)
        return;
    m_modal = {std::move(activity), false};
    m_changed = true;
}

void RuntimeLayoutManager::PublicationDraft::clear() noexcept
{
    m_changed |= !m_candidate.empty() || m_dialogue_visible || m_dialogue_foreground ||
                 m_modal.handle.has_value();
    m_candidate.clear();
    m_dialogue_visible = false;
    m_dialogue_foreground = false;
    m_modal = {};
}

RuntimeLayoutManager::UpdateResult
RuntimeLayoutManager::publish(const std::function<UpdateResult(PublicationDraft&)>& prepare,
                              const LayoutPublicationAdmission& admit)
{
    if (!m_host)
        return UpdateResult::failure(
            failure("layout.host_unavailable", "Layout realization host is unavailable"));

    PublicationDraft draft(*this);
    auto prepared = prepare(draft);
    if (!prepared)
        return prepared;
    if (!draft.m_changed)
        return admit ? admit() : UpdateResult::success();
    auto reconciled = reconcile_candidate(draft.m_candidate, admit, draft.m_dialogue_visible,
                                          draft.m_dialogue_foreground, draft.m_modal);
    if (!reconciled)
        return reconciled;
    m_mounted_layouts = std::move(draft.m_candidate);
    m_next_instance_id = draft.m_next_instance_id;
    m_dialogue_visible = draft.m_dialogue_visible;
    m_dialogue_foreground = draft.m_dialogue_foreground;
    m_modal = draft.m_modal;
    return UpdateResult::success();
}

RuntimeLayoutManager::MountResult RuntimeLayoutManager::mount(RuntimeLayoutMountRequest request)
{
    std::optional<core::MountedLayoutInstanceId> mounted;
    auto published = publish([&](PublicationDraft& draft) {
        auto result = draft.mount(std::move(request));
        if (!result)
            return UpdateResult::failure(std::move(result).error());
        mounted = result.value();
        return UpdateResult::success();
    });
    if (!published)
        return MountResult::failure(std::move(published).error());
    return MountResult::success(*mounted);
}

RuntimeLayoutManager::UpdateResult RuntimeLayoutManager::update(core::MountedLayoutInstanceId id,
                                                                RuntimeLayoutMountRequest request)
{
    return publish([&](PublicationDraft& draft) { return draft.update(id, std::move(request)); });
}

RuntimeLayoutManager::MountResult RuntimeLayoutManager::mount_builtin_title(bool visible)
{
    RuntimeLayoutMountRequest request;
    request.source = RuntimeLayoutBuiltinSource{RuntimeLayoutBuiltinDocument::Title};
    request.policy.visibility =
        visible ? core::LayoutVisibility::Visible : core::LayoutVisibility::Hidden;
    return mount(std::move(request));
}

RuntimeLayoutManager::MountResult RuntimeLayoutManager::mount_builtin_game_hud(bool visible)
{
    RuntimeLayoutMountRequest request;
    request.source = RuntimeLayoutBuiltinSource{RuntimeLayoutBuiltinDocument::GameHud};
    request.policy.visibility =
        visible ? core::LayoutVisibility::Visible : core::LayoutVisibility::Hidden;
    return mount(std::move(request));
}

RuntimeLayoutManager::MountResult RuntimeLayoutManager::mount_builtin_pause_menu(bool visible)
{
    RuntimeLayoutMountRequest request;
    request.source = RuntimeLayoutBuiltinSource{RuntimeLayoutBuiltinDocument::PauseMenu};
    request.policy.visibility =
        visible ? core::LayoutVisibility::Visible : core::LayoutVisibility::Hidden;
    return mount(std::move(request));
}

RuntimeLayoutManager::MountResult
RuntimeLayoutManager::mount_game_hud_layout(std::string layout_id,
                                            std::optional<std::int32_t> local_order, bool visible)
{
    RuntimeLayoutMountRequest request;
    request.layout_id = std::move(layout_id);
    request.source = RuntimeLayoutAssetSource{layout_asset_path(request.layout_id)};
    request.system_role = core::compiled::SystemLayoutRole::GameHud;
    request.policy.local_order = local_order.value_or(0);
    request.policy.visibility =
        visible ? core::LayoutVisibility::Visible : core::LayoutVisibility::Hidden;
    return mount(std::move(request));
}

bool RuntimeLayoutManager::PublicationDraft::replace_policy(core::MountedLayoutInstanceId id,
                                                            core::MountedLayoutPolicy policy)
{
    const auto it = std::find_if(m_candidate.begin(), m_candidate.end(),
                                 [id](const auto& value) { return value.mounted.instance == id; });
    if (it == m_candidate.end())
        return false;
    it->mounted.policy = std::move(policy);
    m_changed = true;
    return true;
}

bool RuntimeLayoutManager::replace_policy(core::MountedLayoutInstanceId id,
                                          core::MountedLayoutPolicy policy)
{
    return static_cast<bool>(publish([&](PublicationDraft& draft) {
        if (!draft.replace_policy(id, std::move(policy)))
            return UpdateResult::failure(
                failure("layout.instance_missing", "Mounted Layout instance does not exist"));
        return UpdateResult::success();
    }));
}

RuntimeLayoutManager::UpdateResult RuntimeLayoutManager::reveal_modal_activity()
{
    if (!m_modal.handle || m_modal.revealed)
        return UpdateResult::success();
    return publish([](PublicationDraft& draft) {
        draft.m_modal.revealed = true;
        draft.m_changed = true;
        return UpdateResult::success();
    });
}

bool RuntimeLayoutManager::show(core::MountedLayoutInstanceId id)
{
    const auto* existing = find(id);
    if (!existing)
        return false;
    auto policy = existing->mounted.policy;
    policy.visibility = core::LayoutVisibility::Visible;
    return replace_policy(id, std::move(policy));
}

bool RuntimeLayoutManager::hide(core::MountedLayoutInstanceId id)
{
    const auto* existing = find(id);
    if (!existing)
        return false;
    auto policy = existing->mounted.policy;
    policy.visibility = core::LayoutVisibility::Hidden;
    return replace_policy(id, std::move(policy));
}

bool RuntimeLayoutManager::unmount(core::MountedLayoutInstanceId id)
{
    if (!m_host)
        return false;
    auto candidate = m_mounted_layouts;
    const auto it = std::find_if(candidate.begin(), candidate.end(),
                                 [id](const auto& value) { return value.mounted.instance == id; });
    if (it == candidate.end())
        return false;
    candidate.erase(it);
    if (!reconcile_candidate(candidate, {}, m_dialogue_visible, m_dialogue_foreground, m_modal))
        return false;
    m_mounted_layouts = std::move(candidate);
    return true;
}

void RuntimeLayoutManager::reset()
{
    if (m_host) {
        const std::vector<RuntimeMountedLayout> empty;
        (void)m_host->reconcile_layouts(empty);
    }
    m_mounted_layouts.clear();
    m_dialogue_visible = false;
    m_dialogue_foreground = false;
    m_modal = {};
}

const RuntimeMountedLayout* RuntimeLayoutManager::find(core::MountedLayoutInstanceId id) const
{
    const auto it = std::find_if(m_mounted_layouts.begin(), m_mounted_layouts.end(),
                                 [id](const auto& value) { return value.mounted.instance == id; });
    return it == m_mounted_layouts.end() ? nullptr : &*it;
}

core::MountedLayoutPolicy
RuntimeLayoutManager::effective_policy(const RuntimeMountedLayout& layout) const noexcept
{
    auto policy = layout.mounted.policy;
    if (!m_modal.handle)
        return policy;
    if (layout.activity_bounds) {
        if (!m_modal.revealed)
            policy.visibility = core::LayoutVisibility::Hidden;
        return policy;
    }
    const auto suppression = modal_suppression(layout, m_modal);
    if (suppression == LayoutModalSuppression::None)
        return policy;
    policy.input = core::LayoutInputMode::None;
    policy.gameplay_pause = core::GameplayPausePolicy::Continue;
    policy.escape_dismissal = core::EscapeDismissalPolicy::Ignore;
    if (suppression == LayoutModalSuppression::Hidden)
        policy.visibility = core::LayoutVisibility::Hidden;
    return policy;
}

core::LayoutInputMode
RuntimeLayoutManager::screen_input_mode(const RuntimeMountedLayout& layout) const noexcept
{
    const auto policy = effective_policy(layout);
    const bool idle_dialogue = layout.system_role == core::compiled::SystemLayoutRole::Dialogue &&
                               !layout.semantic_owner && !m_dialogue_foreground;
    return idle_dialogue ||
                   layout.composition_group == core::PresentationCompositionGroup::LayoutSurface ||
                   policy.visibility != core::LayoutVisibility::Visible
               ? core::LayoutInputMode::None
               : policy.input;
}

bool RuntimeLayoutManager::admits_display_input(
    core::LayoutMountOccurrenceId occurrence) const noexcept
{
    bool live = false;
    for (const auto& layout : m_mounted_layouts) {
        const auto mode = screen_input_mode(layout);
        if (layout.occurrence == occurrence)
            live = mode != core::LayoutInputMode::None;
        else if (mode == core::LayoutInputMode::BlockGameplay ||
                 mode == core::LayoutInputMode::Modal)
            return false;
    }
    return live;
}

RuntimeLayoutInputPolicyEvaluation RuntimeLayoutManager::evaluate_input_policy() const noexcept
{
    const RuntimeMountedLayout* governing = nullptr;
    auto mode = core::LayoutInputMode::None;
    for (const auto& layout : m_mounted_layouts) {
        const auto input = screen_input_mode(layout);
        if (input == core::LayoutInputMode::None)
            continue;
        if (!governing || input_strength(input) > input_strength(mode) ||
            (input == mode && ordered_before(*governing, layout))) {
            governing = &layout;
            mode = input;
        }
    }
    if (!governing)
        return {};
    return {.gameplay = mode == core::LayoutInputMode::Normal
                            ? GameplayInputDisposition::Eligible
                            : GameplayInputDisposition::BlockedByLayout,
            .governing_instance = governing->mounted.instance,
            .governing_mode = mode};
}

bool RuntimeLayoutManager::has_input_authority(
    core::LayoutMountOccurrenceId occurrence) const noexcept
{
    const auto layout =
        std::ranges::find(m_mounted_layouts, occurrence, &RuntimeMountedLayout::occurrence);
    if (layout == m_mounted_layouts.end())
        return false;
    const auto requested = effective_policy(*layout);
    if (requested.visibility != core::LayoutVisibility::Visible ||
        requested.input == core::LayoutInputMode::None)
        return false;
    const auto policy = evaluate_input_policy();
    if (policy.gameplay == GameplayInputDisposition::Eligible)
        return true;
    const auto* governing = policy.governing_instance ? find(*policy.governing_instance) : nullptr;
    return governing && !ordered_before(*layout, *governing);
}

std::optional<RuntimeLayoutDismissal> RuntimeLayoutManager::escape_dismissal_target() const noexcept
{
    for (auto it = m_mounted_layouts.rbegin(); it != m_mounted_layouts.rend(); ++it) {
        const auto& mounted = it->mounted;
        const auto policy = effective_policy(*it);
        if (policy.visibility != core::LayoutVisibility::Visible)
            continue;
        if (policy.escape_dismissal == core::EscapeDismissalPolicy::Dismiss)
            return RuntimeLayoutDismissal{.instance = mounted.instance, .owner = mounted.owner};
        if (policy.input == core::LayoutInputMode::Modal)
            return std::nullopt;
    }
    return std::nullopt;
}

bool RuntimeLayoutManager::dismiss_escape_target(const RuntimeLayoutDismissal& dismissal)
{
    const auto* layout = find(dismissal.instance);
    return layout && layout->mounted.owner == dismissal.owner && unmount(dismissal.instance);
}

core::Result<void, core::Diagnostics> RuntimeLayoutManager::reconcile_candidate(
    std::vector<RuntimeMountedLayout>& candidate, const LayoutPublicationAdmission& admit,
    bool dialogue_visible, bool dialogue_foreground, const ModalActivity& modal)
{
    if (!m_host)
        return core::Result<void, core::Diagnostics>::failure(
            failure("layout.host_unavailable", "Layout realization host is unavailable"));
    std::sort(candidate.begin(), candidate.end(), ordered_before);
    auto effective = candidate;
    for (auto& layout : effective) {
        layout.modal_suppression = modal_suppression(layout, modal);
        if (layout.activity_bounds && !modal.revealed)
            layout.mounted.policy.visibility = core::LayoutVisibility::Hidden;
        if (layout.system_role != core::compiled::SystemLayoutRole::Dialogue ||
            layout.semantic_owner)
            continue;
        if (!dialogue_visible)
            layout.mounted.policy.visibility = core::LayoutVisibility::Hidden;
        if (!dialogue_foreground)
            layout.mounted.policy.input = core::LayoutInputMode::None;
    }
    return m_host->reconcile_layouts(effective, admit);
}

} // namespace noveltea::presentation
