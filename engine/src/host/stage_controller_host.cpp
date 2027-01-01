#include "host/stage_controller_host.hpp"

#include "noveltea/core/runtime_diagnostic_context.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <set>

#ifdef __APPLE__
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <xlocale.h>
#endif

namespace noveltea::host {
namespace {

// Encode the module identity as a Lua literal, not executable source.
std::string lua_literal(std::string_view value)
{
    std::string result = "\"";
    for (unsigned char ch : value) {
        result += '\\';
        result += static_cast<char>('0' + ch / 100);
        result += static_cast<char>('0' + (ch / 10) % 10);
        result += static_cast<char>('0' + ch % 10);
    }
    result += '"';
    return result;
}

std::string lua_value(const core::PersistableValue& value)
{
    return std::visit(
        [](const auto& item) -> std::string {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, std::monostate>) {
                return "Data.null";
            } else if constexpr (std::is_same_v<T, bool>) {
                return item ? "true" : "false";
            } else if constexpr (std::is_same_v<T, std::int64_t>) {
                // The minimum has no positive counterpart for Lua to negate.
                return item == std::numeric_limits<std::int64_t>::min()
                           ? "(-9223372036854775807-1)"
                           : "(" + std::to_string(item) + ")";
            } else if constexpr (std::is_same_v<T, double>) {
                // An integer mantissa with a binary exponent is exact and has no locale separator.
                int exponent = 0;
                const auto mantissa =
                    static_cast<std::int64_t>(std::ldexp(std::frexp(item, &exponent), 53));
                char digits[17]{};
                const auto end =
                    std::to_chars(digits, digits + 16, mantissa < 0 ? -mantissa : mantissa, 16);
                return std::string(std::signbit(item) ? "(-0x" : "(0x") +
                       std::string(digits, end.ptr) + "p" + std::to_string(exponent - 53) + ")";
            } else if constexpr (std::is_same_v<T, std::string>) {
                return lua_literal(item);
            } else {
                std::string result = "{";
                for (const auto& entry : item) {
                    if constexpr (std::is_same_v<T, core::PersistableValue::Object>)
                        result += "[" + lua_literal(entry.first) + "]=" + lua_value(entry.second);
                    else
                        result += lua_value(entry);
                    result += ",";
                }
                return result + "}";
            }
        },
        value.value);
}

std::string seconds(std::chrono::microseconds delta)
{
    // Integer microseconds preserve deterministic conversion without locale.
    return std::to_string(delta.count()) + "/1000000";
}

core::Diagnostic controller_diagnostic(const core::MountedStageNode& node,
                                       const core::StageControllerAttachment& attachment,
                                       std::string code, std::string message,
                                       core::ErrorSeverity severity = core::ErrorSeverity::Error)
{
    return {.code = std::move(code),
            .message = "Stage Controller '" + attachment.script.text() + "' occurrence " +
                       std::to_string(node.occurrence.number()) + ": " + message,
            .severity = severity,
            .runtime_context = std::make_shared<const core::RuntimeDiagnosticContext>(
                core::RuntimeDiagnosticContext{core::ScriptRuntimeContext{attachment.script}})};
}

bool admits_input(const core::StageSnapshot& snapshot, const core::MountedStage& stage)
{
    return std::ranges::any_of(snapshot.outputs, [&](const auto& output) {
        const auto* viewport = std::get_if<core::ViewportOutput>(&output.target);
        return output.stage == stage.key && viewport && viewport->visible && viewport->admits_input;
    });
}

std::string lua_number(float value)
{
    if (!std::isfinite(value))
        return "0";
    char buffer[64];
#ifdef __APPLE__
    // Floating-point to_chars is unavailable on the macOS 11 player target.
    // Match the shortest float round-trip using the C numeric locale, as in
    // message_realization.cpp. Lua numeric literals must never use locale separators.
    locale_t c_locale = newlocale(LC_NUMERIC_MASK, "C", nullptr);
    if (c_locale == nullptr)
        return "0";
    for (int precision = 1; precision <= std::numeric_limits<float>::max_digits10; ++precision) {
        const int written = snprintf_l(buffer, sizeof(buffer), c_locale, "%.*g", precision,
                                       static_cast<double>(value));
        if (written <= 0 || static_cast<std::size_t>(written) >= sizeof(buffer))
            continue;
        char* parsed_end = nullptr;
        if (strtof_l(buffer, &parsed_end, c_locale) == value && parsed_end == buffer + written) {
            freelocale(c_locale);
            return std::string(buffer, static_cast<std::size_t>(written));
        }
    }
    freelocale(c_locale);
    return "0";
#else
    const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value);
    return result.ec == std::errc{} ? std::string(buffer, result.ptr) : "0";
#endif
}

std::string lua_vector(Vec3 value)
{
    return "{x=" + lua_number(value.x) + ",y=" + lua_number(value.y) + ",z=" + lua_number(value.z) +
           "}";
}

} // namespace

core::Result<void, script::ScriptError> StageControllerHost::initialize(
    const core::CompiledProject& project, const runtime::ScriptSourcePort& sources,
    std::function<void(const script::ScriptDebugMessage&)> sink,
    std::function<bool(const core::AssetId&)> cursor_image_ready,
    script::StageControllerTransientForest::Admission transient_admission,
    script::ControllerSfx sfx, script::ControllerSfxRetire retire_sfx)
{
    return initialize_resources(core::StageControllerResourceView(&project), sources,
                                std::move(sink), std::move(cursor_image_ready),
                                std::move(transient_admission), std::move(sfx),
                                std::move(retire_sfx), false);
}

core::Result<void, script::ScriptError> StageControllerHost::initialize_preview(
    const core::StageControllerResourceCatalog& resources, const runtime::ScriptSourcePort& sources,
    std::function<void(const script::ScriptDebugMessage&)> sink,
    std::function<bool(const core::AssetId&)> cursor_image_ready,
    script::StageControllerTransientForest::Admission transient_admission,
    script::ControllerSfx sfx, script::ControllerSfxRetire retire_sfx)
{
    return initialize_resources(core::StageControllerResourceView(&resources), sources,
                                std::move(sink), std::move(cursor_image_ready),
                                std::move(transient_admission), std::move(sfx),
                                std::move(retire_sfx), true);
}

core::Result<void, script::ScriptError> StageControllerHost::initialize_resources(
    core::StageControllerResourceView resources, const runtime::ScriptSourcePort& sources,
    std::function<void(const script::ScriptDebugMessage&)> sink,
    std::function<bool(const core::AssetId&)> cursor_image_ready,
    script::StageControllerTransientForest::Admission transient_admission,
    script::ControllerSfx sfx, script::ControllerSfxRetire retire_sfx, bool preview)
{
    reset();
    m_scripts.set_debug_sink(std::move(sink));
    auto initialized = m_scripts.initialize({&sources});
    if (!initialized)
        return initialized;
    auto prepared = m_scripts.prepare_controller_modules(resources.scripts(), resources.assets(),
                                                         resources.localization());
    if (!prepared)
        reset();
    else {
        m_project = resources;
        m_preview = preview;
        m_cursor_image_ready = std::move(cursor_image_ready);
        m_transient_admission = std::move(transient_admission);
        m_transients = std::make_shared<script::StageControllerTransientForest>(
            m_transient_admission, m_counters ? &m_counters->second : nullptr);
        m_sfx = std::move(sfx);
        m_retire_sfx = std::move(retire_sfx);
    }
    return prepared;
}

void StageControllerHost::reset() noexcept
{
    m_capture.reset();
    m_lock.reset();
    m_lock_changes.clear();
    m_activity_mount.reset();
    for (auto& [_, occurrence] : m_occurrences)
        occurrence.context->retire();
    m_occurrences.clear();
    m_samples.clear();
    m_project = {};
    m_preview = false;
    m_preview_activity.reset();
    m_preview_inputs.clear();
    m_cursor_image_ready = {};
    m_ui_event_admission = {};
    m_transients.reset();
    m_transient_admission = {};
    m_sfx = {};
    m_retire_sfx = {};
    m_scripts.shutdown();
}

void StageControllerHost::set_locale(std::string_view locale)
{
    m_scripts.set_runtime_locale(locale);
}

std::shared_ptr<const core::StageSnapshot>
StageControllerHost::compose_transients(std::shared_ptr<const core::StageSnapshot> base) const
{
    if (!base || !m_transients || m_transients->empty())
        return base;
    return std::make_shared<const core::StageSnapshot>(m_transients->compose(*base));
}

void StageControllerHost::retire_unmounted(const core::StageSnapshot& snapshot)
{
    std::set<core::StageOccurrenceId> live;
    for (const auto& stage : snapshot.stages)
        for (const auto& node : stage.nodes)
            if (std::ranges::any_of(node.attachments, [](const auto& item) {
                    return std::holds_alternative<core::StageControllerAttachment>(item);
                }))
                live.insert(node.occurrence);
    std::erase_if(m_occurrences, [&](auto& item) {
        if (live.contains(item.first))
            return false;
        item.second.context->retire();
        if (m_capture && m_capture->owner == item.first)
            m_capture.reset();
        if (m_lock && m_lock->owner == item.first)
            m_lock.reset();
        m_scripts.destroy_environment(item.second.environment);
        return true;
    });
    if (m_transients)
        m_transients->prune(snapshot);
    rebuild_samples(snapshot);
}

std::optional<bool> StageControllerHost::invoke(
    Occurrence& occurrence, const core::MountedStageNode& node, const core::StageSnapshot& snapshot,
    const core::StageEvaluationSamples& samples, const runtime::RuntimeCapabilityIssuer& issuer,
    bool read_only, ControllerCallback callback, std::string_view args,
    StageControllerFrameResult& result)
{
    if (occurrence.faulted || occurrence.activity_settled || result.terminal())
        return std::nullopt;
    const auto name = controller_callback_names[static_cast<std::size_t>(callback)];
    const auto& attachment = occurrence.attachment;
    const bool preview_primary = m_preview_activity == node.occurrence;
    const bool primary =
        attachment.activity_contract && node.key.address.composition_instances.empty() &&
        (preview_primary || (snapshot.activity && node.key.mount == snapshot.activity->mount));
    std::string source =
        "(function() local entry = import(" + lua_literal(attachment.script.text()) + ")\n";
    source += "local callback = entry." + std::string(name) + "\n";
    source += "if callback == nil then return false end; assert(type(callback) == 'function'); "
              "return callback(__nt_controller_ctx";
    if (primary && callback == ControllerCallback::Mount) {
        source += ", __nt_controller_ctx.inputs";
    } else if (!args.empty()) {
        source += ", ";
        source += args;
    }
    source += ") == true end)()";
    occurrence.context->set_motion_sample(m_motion_samples);
    occurrence.context->set_outputs(m_outputs);
    occurrence.context->prepare_pointer_capture(callback == ControllerCallback::PointerDown &&
                                                    !m_capture && !m_lock,
                                                m_capture && m_capture->owner == node.occurrence);
    occurrence.context->prepare_pointer_lock((!m_lock || m_lock->owner == node.occurrence) &&
                                             (!m_capture || m_capture->owner == node.occurrence));
    if (m_counters)
        ++m_counters->first;
    // Event dispatch starts from the last merged frame rather than the
    // parent-first frame accumulator. Reconstruct the Model channels without
    // this owner so a stop/replace cannot resurrect an earlier clip sample.
    std::optional<core::StageEvaluationSamples> event_samples;
    if (callback != ControllerCallback::Mount && callback != ControllerCallback::FixedUpdate &&
        callback != ControllerCallback::Update &&
        std::ranges::any_of(occurrence.context->samples(), [](const auto& entry) {
            return !entry.second.model_clip_nodes.empty() ||
                   !entry.second.model_clip_morphs.empty() ||
                   !entry.second.model_node_visibility.empty() ||
                   !entry.second.model_morph_weights.empty() ||
                   entry.second.model_humanoid != core::ModelHumanoidChannels{} ||
                   entry.second.model_gaze || entry.second.model_pointer_gaze ||
                   !entry.second.model_ik.empty() || entry.second.model_wind;
        })) {
        event_samples = samples;
        script::ControllerSamples others;
        for (const auto& stage : snapshot.stages)
            for (const auto& target : stage.nodes) {
                const auto found = m_occurrences.find(target.occurrence);
                if (target.occurrence != node.occurrence && found != m_occurrences.end() &&
                    !found->second.faulted)
                    script::merge_controller_samples(others, found->second.context->samples());
            }
        for (auto& [id, sample] : event_samples->controllers) {
            const auto found = others.find(id);
            sample.model_nodes = found == others.end()
                                     ? std::map<std::uint32_t, core::TransformOverride>{}
                                     : found->second.model_nodes;
            sample.model_clip_nodes.clear();
            sample.model_clip_morphs =
                found == others.end() ? core::ModelMorphPose{} : found->second.model_clip_morphs;
            sample.model_node_visibility = found == others.end()
                                               ? std::map<std::uint32_t, bool>{}
                                               : found->second.model_node_visibility;
            sample.model_morph_weights = found == others.end() ? std::map<std::string, double>{}
                                                               : found->second.model_morph_weights;
            sample.model_humanoid = found == others.end() ? core::ModelHumanoidChannels{}
                                                          : found->second.model_humanoid;
            sample.model_gaze = found == others.end() ? std::nullopt : found->second.model_gaze;
            sample.model_pointer_gaze =
                found == others.end() ? std::nullopt : found->second.model_pointer_gaze;
            sample.model_ik =
                found == others.end() ? std::vector<core::ModelIkIntent>{} : found->second.model_ik;
            sample.model_wind = found == others.end() ? std::nullopt : found->second.model_wind;
            sample.model_activity_local =
                found != others.end() && found->second.model_activity_local;
        }
    }
    auto invoked = m_scripts.invoke_controller_callback(
        occurrence.environment,
        {.source = std::move(source),
         .chunk_name = "controller:" + attachment.script.text() + ":" + std::string(name),
         .owner = std::nullopt,
         .invocation = std::nullopt,
         .source_context = {},
         .result_kind = runtime::ScriptInvocationResultKind::Boolean,
         .asset_path = std::nullopt},
        issuer,
        (m_preview || read_only || snapshot.activity)
            ? std::nullopt
            : std::optional{core::ControllerCommandBatchInput{node.occurrence, node.key, {}}},
        occurrence.context, &snapshot, event_samples ? &*event_samples : &samples);
    for (auto& diagnostic : occurrence.context->take_diagnostics())
        result.diagnostics.push_back(
            controller_diagnostic(node, attachment, std::move(diagnostic.code),
                                  std::move(diagnostic.message), diagnostic.severity));
    if (!invoked) {
        occurrence.faulted = true;
        occurrence.fault_message = invoked.error().message;
        if (m_capture && m_capture->owner == node.occurrence)
            m_capture.reset();
        if (m_lock && m_lock->owner == node.occurrence)
            m_lock.reset();
        occurrence.context->retire();
        if (m_transients && m_transient_admission) {
            rebuild_samples(snapshot);
            auto cleaned = m_transient_admission(m_transients->compose(snapshot));
            if (!cleaned)
                for (auto& diagnostic : cleaned.error())
                    result.diagnostics.push_back(std::move(diagnostic));
        }
        if (preview_primary) {
            result.preview_settlement =
                script::PreviewActivitySettlement{core::StageActivitySettlement::Faulted, {}, {}};
            occurrence.activity_settled = true;
            clear_input();
        } else if (primary) {
            result.activity_completion =
                core::CompleteStageActivityInput{snapshot.activity->session,
                                                 snapshot.activity->owner,
                                                 snapshot.activity->handle,
                                                 core::StageActivitySettlement::Faulted,
                                                 {},
                                                 {},
                                                 {}};
            occurrence.activity_settled = true;
            clear_input();
        }
        result.diagnostics.push_back(controller_diagnostic(
            node, attachment, "stage.controller_fault", invoked.error().message));
        return std::nullopt;
    }
    occurrence.context->commit_hud();
    occurrence.context->flush_stage_impulses(m_stage_impulse_sink);
    occurrence.context->flush_particle_bursts(m_particle_burst_sink);
    auto signals = occurrence.context->take_preview_signals();
    if (occurrence.context->capture_request() ==
            script::StageControllerContext::CaptureRequest::Release &&
        m_capture && m_capture->owner == node.occurrence)
        m_capture.reset();
    apply_pointer_lock_request(occurrence, node.occurrence);
    result.preview_signals.insert(result.preview_signals.end(),
                                  std::make_move_iterator(signals.begin()),
                                  std::make_move_iterator(signals.end()));
    auto& value = invoked.value();
    if (auto terminal = occurrence.context->take_preview_settlement()) {
        if (preview_primary) {
            result.preview_settlement = std::move(terminal);
            occurrence.activity_settled = true;
            clear_input();
        }
    }
    if (auto terminal = occurrence.context->take_activity_completion()) {
        if (primary) {
            result.activity_completion = std::move(terminal);
            occurrence.activity_settled = true;
            clear_input();
        }
    }
    if (value.batch && !value.batch->commands.empty())
        result.batches.push_back(std::move(*value.batch));
    const auto* completed = std::get_if<runtime::ScriptInvocationCompleted>(&value.outcome);
    const auto* consumed = completed ? std::get_if<bool>(&completed->value) : nullptr;
    return consumed && *consumed;
}

StageControllerFrameResult
StageControllerHost::advance(const core::StageSnapshot& snapshot,
                             const core::RuntimeClockUpdate& clock,
                             const runtime::RuntimeCapabilityIssuer& issuer,
                             const core::StageEvaluationSamples& base, bool read_only)
{
    StageControllerFrameResult result;
    const auto activity_mount =
        snapshot.activity ? std::optional{snapshot.activity->mount} : std::nullopt;
    if (m_activity_mount != activity_mount) {
        clear_input();
        end_pointer_lock(core::StagePointerLockReason::Blocked);
        m_activity_mount = activity_mount;
    }
    struct Entry {
        const core::MountedStageNode* node;
        const core::StageControllerAttachment* attachment;
        std::size_t depth;
    };
    std::vector<Entry> entries;
    for (const auto& stage : snapshot.stages) {
        std::map<core::StageOccurrenceId, std::size_t> depths;
        for (const auto& node : stage.nodes) {
            // Mounted Stage nodes are emitted parent-first by lowering.
            const auto depth = node.parent ? depths[*node.parent] + 1 : 0;
            depths.emplace(node.occurrence, depth);
            for (const auto& attachment : node.attachments)
                if (const auto* controller =
                        std::get_if<core::StageControllerAttachment>(&attachment)) {
                    entries.push_back({&node, controller, depth});
                }
        }
    }
    retire_unmounted(snapshot);
    std::stable_sort(entries.begin(), entries.end(),
                     [](const Entry& a, const Entry& b) { return a.depth < b.depth; });
    if (m_capture) {
        const auto owner = m_occurrences.find(m_capture->owner);
        const auto augmented =
            compose_transients(std::make_shared<const core::StageSnapshot>(snapshot));
        const bool target_live = std::ranges::any_of(augmented->stages, [&](const auto& stage) {
            return admits_input(snapshot, stage) &&
                   std::ranges::any_of(stage.nodes, [&](const auto& node) {
                       return node.occurrence == m_capture->target;
                   });
        });
        if (!target_live || owner == m_occurrences.end() || owner->second.faulted ||
            (clock.gameplay_paused &&
             owner->second.attachment.clock == core::LayoutClockDomain::Gameplay))
            m_capture.reset();
    }
    validate_pointer_lock(snapshot, clock.gameplay_paused);
    deliver_pointer_lock_changes(snapshot, issuer, base, read_only, result);
    auto samples = base;
    samples.controllers.clear();
    suppress_faulted_overlay_regions(snapshot, samples.controllers); // For picks in callbacks.
    for (const auto& entry : entries) {
        const auto& node = *entry.node;
        const auto& attachment = *entry.attachment;
        auto found = m_occurrences.find(node.occurrence);
        if (found == m_occurrences.end()) {
            auto environment = m_scripts.create_controller_environment();
            found = m_occurrences
                        .emplace(node.occurrence,
                                 Occurrence{attachment,
                                            environment ? environment.value()
                                                        : script::ScriptEnvironmentHandle{},
                                            std::make_shared<script::StageControllerContext>(
                                                node.occurrence, m_project, m_cursor_image_ready,
                                                m_transients, m_sfx, m_retire_sfx, m_preview),
                                            {},
                                            !environment})
                        .first;
            found->second.context->set_audio_trigger(m_audio_trigger);
            if (attachment.hud_layout)
                found->second.context->set_hud_contract(
                    m_project.hud_contract(*attachment.hud_layout));
            found->second.context->set_character_blink_trigger(m_character_blink_trigger);
            if (m_preview_activity == node.occurrence)
                found->second.context->set_preview_activity_inputs(m_preview_inputs);
            if (!environment) {
                found->second.fault_message = environment.error().message;
                result.diagnostics.push_back(controller_diagnostic(
                    node, attachment, "stage.controller_fault", environment.error().message));
            }
        }
        auto& occurrence = found->second;
        if (occurrence.faulted) {
            if (m_preview_activity == node.occurrence && !occurrence.activity_settled) {
                result.preview_settlement = script::PreviewActivitySettlement{
                    core::StageActivitySettlement::Faulted, {}, {}};
                occurrence.activity_settled = true;
            }
            if (snapshot.activity && node.key.mount == snapshot.activity->mount &&
                attachment.activity_contract && node.key.address.composition_instances.empty() &&
                !occurrence.activity_settled) {
                result.activity_completion =
                    core::CompleteStageActivityInput{snapshot.activity->session,
                                                     snapshot.activity->owner,
                                                     snapshot.activity->handle,
                                                     core::StageActivitySettlement::Faulted,
                                                     {},
                                                     {},
                                                     {}};
                occurrence.activity_settled = true;
            }
            continue;
        }
        if (occurrence.activity_settled || result.terminal())
            continue;
        occurrence.context->advance_model_clips(snapshot, samples, clock);
        if (clock.gameplay_paused && attachment.clock == core::LayoutClockDomain::Gameplay)
            occurrence.context->clear_input();
        const auto schedule =
            occurrence.clock.advance(clock, attachment.clock, attachment.fixed_step_ms);
        // Retain the last sampled value while the Controller clock is paused.
        // An advancing frame must explicitly renew its disposable Light writes.
        if (occurrence.mounted && (schedule.frame_delta.count() > 0 || schedule.fixed_steps > 0))
            occurrence.context->clear_light_samples();
        if (!occurrence.mounted) {
            occurrence.mounted = true;
            if (!invoke(occurrence, node, snapshot, samples, issuer, read_only,
                        ControllerCallback::Mount, {}, result))
                continue;
        }
        const auto before = result.batches.size();
        if (!occurrence.ui_events.empty() &&
            (schedule.frame_delta.count() > 0 || schedule.fixed_steps > 0))
            deliver_ui_events(occurrence, node, snapshot, samples, issuer, read_only, result);
        for (std::uint32_t step = 0;
             step < schedule.fixed_steps && !occurrence.faulted && !result.terminal(); ++step)
            (void)invoke(occurrence, node, snapshot, samples, issuer, read_only,
                         ControllerCallback::FixedUpdate, seconds(schedule.fixed_delta), result);
        if (!occurrence.faulted && !result.terminal() && schedule.frame_delta.count() > 0)
            (void)invoke(occurrence, node, snapshot, samples, issuer, read_only,
                         ControllerCallback::Update, seconds(schedule.frame_delta), result);
        if (occurrence.faulted)
            continue;
        const bool mutated = result.batches.size() != before;
        if (mutated && occurrence.mutated_last_frame && !occurrence.mutation_warning) {
            occurrence.mutation_warning = true;
            result.diagnostics.push_back(
                controller_diagnostic(node, attachment, "stage.controller_frame_mutation",
                                      "Gameplay writes in consecutive update frames; prefer "
                                      "disposable controller samples",
                                      core::ErrorSeverity::Warning));
        }
        occurrence.mutated_last_frame = mutated;
        script::merge_controller_samples(samples.controllers, occurrence.context->samples());
    }
    m_samples = std::move(samples.controllers);
    suppress_faulted_overlay_regions(snapshot, m_samples);
    return result;
}

std::optional<StageControllerHost::Inspection>
StageControllerHost::inspect(core::StageOccurrenceId owner) const noexcept
{
    const auto found = m_occurrences.find(owner);
    if (found == m_occurrences.end())
        return std::nullopt;
    const auto& occurrence = found->second;
    return Inspection{occurrence.faulted            ? "faulted"
                      : occurrence.activity_settled ? "settled"
                      : occurrence.mounted          ? "mounted"
                                                    : "unmounted",
                      occurrence.fault_message};
}

bool StageControllerHost::activity_continues(const core::StageSnapshot& snapshot) const noexcept
{
    if (!snapshot.activity)
        return false;
    return std::ranges::any_of(snapshot.stages, [&](const auto& stage) {
        return std::ranges::any_of(stage.nodes, [&](const auto& node) {
            if (node.key.mount != snapshot.activity->mount ||
                !node.key.address.composition_instances.empty())
                return false;
            const auto found = m_occurrences.find(node.occurrence);
            return found != m_occurrences.end() && found->second.attachment.activity_contract &&
                   found->second.mounted && !found->second.faulted &&
                   !found->second.activity_settled;
        });
    });
}

const core::PersistableValue*
StageControllerHost::hud_values(core::StageOccurrenceId owner) const noexcept
{
    const auto found = m_occurrences.find(owner);
    if (found == m_occurrences.end() || !found->second.mounted || found->second.faulted ||
        found->second.activity_settled || !found->second.context->hud_contract())
        return nullptr;
    return &found->second.context->hud_values();
}

core::Result<void, core::Diagnostics>
StageControllerHost::queue_ui_event(core::StageOccurrenceId receiver,
                                    core::LayoutMountOccurrenceId sender, std::string name,
                                    core::PersistableValue payload)
{
    using Output = core::Result<void, core::Diagnostics>;
    if (!hud_values(receiver))
        return Output::failure({core::Diagnostic{.code = "layout.hud_disconnected",
                                                 .message = "HUD Controller is unavailable"}});
    auto& occurrence = m_occurrences.find(receiver)->second;
    if (auto valid =
            core::validate_layout_hud_event(*occurrence.context->hud_contract(), name, payload);
        !valid)
        return valid;
    if (occurrence.ui_events.size() >= core::max_hud_pending_events)
        return Output::failure({core::Diagnostic{
            .code = "layout.hud_event_queue_full",
            .message = "HUD event '" + name + "' was rejected because its Controller already has " +
                       std::to_string(core::max_hud_pending_events) + " pending events"}});
    occurrence.ui_events.push_back({sender, std::move(name), std::move(payload)});
    return Output::success();
}

void StageControllerHost::deliver_ui_events(Occurrence& occurrence,
                                            const core::MountedStageNode& node,
                                            const core::StageSnapshot& snapshot,
                                            const core::StageEvaluationSamples& samples,
                                            const runtime::RuntimeCapabilityIssuer& issuer,
                                            bool read_only, StageControllerFrameResult& result)
{
    const auto events = std::exchange(occurrence.ui_events, {});
    if (std::ranges::none_of(snapshot.stages, [&](const auto& stage) {
            return stage.key == node.key.mount && admits_input(snapshot, stage);
        }))
        return;
    for (const auto& event : events) {
        if (occurrence.faulted || occurrence.activity_settled || result.terminal())
            return;
        if (m_ui_event_admission && !m_ui_event_admission(event.sender, node.occurrence))
            continue;
        (void)invoke(occurrence, node, snapshot, samples, issuer, read_only,
                     ControllerCallback::UiEvent,
                     lua_literal(event.name) + ", " + lua_value(event.payload), result);
    }
}

void StageControllerHost::clear_input(bool gameplay_only) noexcept
{
    if (m_capture) {
        const auto owner = m_occurrences.find(m_capture->owner);
        if (!gameplay_only || owner == m_occurrences.end() ||
            owner->second.attachment.clock == core::LayoutClockDomain::Gameplay)
            m_capture.reset();
    }
    for (auto& [_, occurrence] : m_occurrences)
        if (!gameplay_only || occurrence.attachment.clock == core::LayoutClockDomain::Gameplay)
            occurrence.context->clear_input();
    if (m_lock) {
        const auto owner = m_occurrences.find(m_lock->owner);
        if (owner == m_occurrences.end() || owner->second.activity_settled)
            m_lock.reset();
    }
}

core::StagePointerLockState StageControllerHost::pointer_lock_state() const noexcept
{
    using State = core::StagePointerLockState;
    return !m_lock ? State::Released : m_lock->acquired ? State::Acquired : State::Pending;
}

void StageControllerHost::change_pointer_lock(core::StageOccurrenceId owner,
                                              core::StagePointerLockState state,
                                              core::StagePointerLockReason reason)
{
    if (const auto found = m_occurrences.find(owner); found != m_occurrences.end())
        found->second.context->set_pointer_lock_state(state);
    m_lock_changes.push_back({owner, state, reason});
}

void StageControllerHost::acquire_pointer_lock(bool gameplay_paused)
{
    if (!m_lock || m_lock->acquired)
        return;
    const auto owner = m_occurrences.find(m_lock->owner);
    if (gameplay_paused && owner != m_occurrences.end() &&
        owner->second.attachment.clock == core::LayoutClockDomain::Gameplay) {
        end_pointer_lock(core::StagePointerLockReason::Paused);
        return;
    }
    m_lock->acquired = true;
    for (auto& [_, occurrence] : m_occurrences)
        occurrence.context->set_pointer(std::nullopt);
    change_pointer_lock(m_lock->owner, core::StagePointerLockState::Acquired,
                        core::StagePointerLockReason::Granted);
}

void StageControllerHost::end_pointer_lock(core::StagePointerLockReason reason)
{
    if (!m_lock)
        return;
    const auto lock = *std::exchange(m_lock, std::nullopt);
    change_pointer_lock(lock.owner,
                        lock.acquired ? core::StagePointerLockState::Released
                                      : core::StagePointerLockState::Denied,
                        reason);
}

void StageControllerHost::apply_pointer_lock_request(Occurrence& occurrence,
                                                     core::StageOccurrenceId owner)
{
    const auto request = occurrence.context->pointer_lock_request();
    occurrence.context->prepare_pointer_lock(false);
    if (request.release && m_lock && m_lock->owner == owner) {
        m_lock.reset();
        change_pointer_lock(owner, core::StagePointerLockState::Released,
                            core::StagePointerLockReason::Requested);
    }
    if (request.acquire && !m_lock) {
        static std::uint64_t last_request = 0;
        m_lock = PointerLock{.owner = owner, .request = ++last_request};
        change_pointer_lock(owner, core::StagePointerLockState::Pending,
                            core::StagePointerLockReason::Requested);
    }
}

void StageControllerHost::validate_pointer_lock(const core::StageSnapshot& snapshot,
                                                bool gameplay_paused)
{
    if (!m_lock)
        return;
    const auto owner = m_occurrences.find(m_lock->owner);
    if (owner == m_occurrences.end() || owner->second.faulted || owner->second.activity_settled) {
        m_lock.reset();
        return;
    }
    if (gameplay_paused && owner->second.attachment.clock == core::LayoutClockDomain::Gameplay) {
        end_pointer_lock(core::StagePointerLockReason::Paused);
        return;
    }
    if (std::ranges::none_of(snapshot.stages, [&](const auto& stage) {
            return std::ranges::find(stage.nodes, m_lock->owner,
                                     &core::MountedStageNode::occurrence) != stage.nodes.end() &&
                   admits_input(snapshot, stage);
        }))
        end_pointer_lock(core::StagePointerLockReason::Blocked);
}

void StageControllerHost::deliver_pointer_lock_changes(
    const core::StageSnapshot& snapshot, const runtime::RuntimeCapabilityIssuer& issuer,
    const core::StageEvaluationSamples& base, bool read_only, StageControllerFrameResult& result)
{
    if (m_lock_changes.empty())
        return;
    // A change made by one of these callbacks waits for the next delivery.
    const auto changes = std::exchange(m_lock_changes, {});
    auto samples = base;
    for (const auto& change : changes) {
        const auto found = m_occurrences.find(change.owner);
        if (found == m_occurrences.end())
            continue;
        for (const auto& stage : snapshot.stages) {
            const auto node =
                std::ranges::find(stage.nodes, change.owner, &core::MountedStageNode::occurrence);
            if (node == stage.nodes.end())
                continue;
            samples.controllers = m_samples;
            (void)invoke(found->second, *node, snapshot, samples, issuer, read_only,
                         ControllerCallback::PointerLockChanged,
                         lua_literal(core::stage_pointer_lock_state_name(change.state)) + ", " +
                             lua_literal(core::stage_pointer_lock_reason_name(change.reason)),
                         result);
            rebuild_samples(snapshot);
            break;
        }
    }
}

void StageControllerHost::clear_analog(bool gameplay_only) noexcept
{
    for (auto& [_, occurrence] : m_occurrences)
        if (!gameplay_only || occurrence.attachment.clock == core::LayoutClockDomain::Gameplay)
            occurrence.context->clear_analog();
}

bool StageControllerHost::has_cursor_requests() const noexcept
{
    return std::ranges::any_of(m_occurrences, [](const auto& item) {
        const auto& occurrence = item.second;
        return occurrence.mounted && !occurrence.faulted &&
               occurrence.context->pointer_admitted() && occurrence.context->cursor().has_value();
    });
}

std::optional<core::StageControllerCursorSelection>
StageControllerHost::cursor(const core::StageSnapshot& base_snapshot, Vec2 normalized_pointer,
                            const std::optional<core::SpatialHitResult>& hit) const
{
    const auto augmented = m_transients && !m_transients->empty()
                               ? std::optional{m_transients->compose(base_snapshot)}
                               : std::nullopt;
    const auto& snapshot = augmented ? *augmented : base_snapshot;
    const auto request =
        [&](core::StageOccurrenceId id) -> std::optional<core::StageControllerCursorSelection> {
        const auto found = m_occurrences.find(id);
        if (found == m_occurrences.end() || found->second.faulted || !found->second.mounted ||
            !found->second.context->pointer_admitted() || !found->second.context->cursor())
            return std::nullopt;
        return core::StageControllerCursorSelection{id.number(), *found->second.context->cursor()};
    };
    if (m_capture && !m_capture->touch) {
        for (const auto& stage : snapshot.stages)
            if (admits_input(snapshot, stage) &&
                std::ranges::any_of(stage.nodes, [&](const auto& node) {
                    return node.occurrence == m_capture->owner;
                }))
                return request(m_capture->owner);
    }
    if (hit) {
        for (const auto& stage : snapshot.stages) {
            if (!admits_input(snapshot, stage))
                continue;
            auto node =
                std::ranges::find(stage.nodes, hit->node, &core::MountedStageNode::occurrence);
            while (node != stage.nodes.end()) {
                if (auto selected = request(node->occurrence))
                    return selected;
                if (!node->parent)
                    break;
                node = std::ranges::find(stage.nodes, *node->parent,
                                         &core::MountedStageNode::occurrence);
            }
            if (std::ranges::find(stage.nodes, hit->node, &core::MountedStageNode::occurrence) !=
                stage.nodes.end())
                return std::nullopt;
        }
        return std::nullopt;
    }
    // A miss in a pass-through overlay belongs to the underlying Stage. For an
    // ordinary viewport miss, the frontmost eligible mount owns cursor intent.
    for (auto stage = snapshot.stages.rbegin(); stage != snapshot.stages.rend(); ++stage) {
        const bool owns_pointer = std::ranges::any_of(snapshot.outputs, [&](const auto& output) {
            const auto* viewport = std::get_if<core::ViewportOutput>(&output.target);
            return output.stage == stage->key && viewport && viewport->visible &&
                   viewport->admits_input && !viewport->miss_pass_through &&
                   viewport->bounds.contains(normalized_pointer);
        });
        if (!owns_pointer)
            continue;
        for (auto node = stage->nodes.rbegin(); node != stage->nodes.rend(); ++node)
            if (auto selected = request(node->occurrence))
                return selected;
        return std::nullopt;
    }
    return std::nullopt;
}

void StageControllerHost::update_pointer(const core::StageSnapshot& snapshot,
                                         std::optional<Vec2> pointer, bool gameplay_paused)
{
    for (const auto& stage : snapshot.stages) {
        const bool admitted = admits_input(snapshot, stage);
        for (const auto& node : stage.nodes) {
            const auto found = m_occurrences.find(node.occurrence);
            if (found == m_occurrences.end())
                continue;
            auto& occurrence = found->second;
            occurrence.context->set_pointer(
                !(m_lock && m_lock->acquired) && admitted && !occurrence.faulted &&
                        (!gameplay_paused || occurrence.attachment.clock ==
                                                 core::LayoutClockDomain::UnscaledPresentation)
                    ? pointer
                    : std::nullopt);
        }
    }
}

void StageControllerHost::update_analog(const core::StageSnapshot& snapshot,
                                        const core::StageControllerAnalogState& state,
                                        bool gameplay_paused) noexcept
{
    for (const auto& stage : snapshot.stages) {
        const bool admitted = admits_input(snapshot, stage);
        for (const auto& node : stage.nodes) {
            const auto found = m_occurrences.find(node.occurrence);
            if (found == m_occurrences.end())
                continue;
            auto& occurrence = found->second;
            if (admitted && occurrence.mounted && !occurrence.faulted &&
                (!gameplay_paused ||
                 occurrence.attachment.clock == core::LayoutClockDomain::UnscaledPresentation)) {
                occurrence.context->set_analog(state);
            } else {
                occurrence.context->clear_analog();
            }
        }
    }
}

void StageControllerHost::rebuild_samples(const core::StageSnapshot& snapshot)
{
    m_samples.clear();
    for (const auto& stage : snapshot.stages)
        for (const auto& node : stage.nodes) {
            const auto found = m_occurrences.find(node.occurrence);
            if (found != m_occurrences.end() && !found->second.faulted)
                script::merge_controller_samples(m_samples, found->second.context->samples());
        }
    suppress_faulted_overlay_regions(snapshot, m_samples);
}

void StageControllerHost::suppress_faulted_overlay_regions(const core::StageSnapshot& snapshot,
                                                           script::ControllerSamples& samples) const
{
    if (std::ranges::none_of(m_occurrences, [](const auto& entry) { return entry.second.faulted; }))
        return;
    for (const auto& stage : snapshot.stages) {
        if (!core::stage_output_miss_passes(snapshot, stage.key))
            continue;
        std::set<core::StageOccurrenceId> suppressed;
        for (const auto& node : stage.nodes) {
            const auto found = m_occurrences.find(node.occurrence);
            const bool faulted = found != m_occurrences.end()
                                     ? found->second.faulted
                                     : node.parent && suppressed.contains(*node.parent);
            if (!faulted)
                continue;
            suppressed.insert(node.occurrence);
            for (const auto& attachment : node.attachments)
                if (const auto* region = std::get_if<core::InputRegion>(&attachment))
                    samples[node.occurrence].region_admission.insert_or_assign(region->id, false);
        }
    }
}

StageControllerFrameResult
StageControllerHost::route_key(const core::StageSnapshot& snapshot, core::StageControllerKey key,
                               bool down, bool gameplay_paused,
                               const runtime::RuntimeCapabilityIssuer& issuer,
                               const core::StageEvaluationSamples& base, bool read_only,
                               bool semantic_arbitrated, bool semantic_cancel)
{
    StageControllerFrameResult result;
    if (key == core::StageControllerKey::Unknown || key == core::StageControllerKey::Count)
        return result;
    const bool escape =
        semantic_cancel || (!semantic_arbitrated && (key == core::StageControllerKey::Escape ||
                                                     key == core::StageControllerKey::GamepadEast));
    if (escape && m_preview_activity) {
        const auto found = m_occurrences.find(*m_preview_activity);
        if (found != m_occurrences.end()) {
            auto& occurrence = found->second;
            if (occurrence.attachment.escape_behavior ==
                core::StageControllerEscapeBehavior::CancelActivity) {
                result.consumed = true;
                if (down && !occurrence.faulted && !occurrence.activity_settled &&
                    occurrence.attachment.activity_contract &&
                    occurrence.attachment.activity_contract->allow_cancel) {
                    result.preview_settlement = script::PreviewActivitySettlement{
                        core::StageActivitySettlement::Cancelled, {}, {}};
                    occurrence.activity_settled = true;
                    clear_input();
                }
                return result;
            }
            if (occurrence.attachment.escape_behavior ==
                core::StageControllerEscapeBehavior::ShellPause)
                return result;
        }
    }
    if (escape && snapshot.activity) {
        for (const auto& stage : snapshot.stages) {
            if (stage.key != snapshot.activity->mount)
                continue;
            for (const auto& node : stage.nodes) {
                const auto found = m_occurrences.find(node.occurrence);
                if (found == m_occurrences.end() || !node.key.address.composition_instances.empty())
                    continue;
                auto& occurrence = found->second;
                if (!occurrence.attachment.activity_contract)
                    continue;
                if (occurrence.attachment.escape_behavior ==
                    core::StageControllerEscapeBehavior::CancelActivity) {
                    result.consumed = true;
                    if (down && !occurrence.faulted && !occurrence.activity_settled &&
                        occurrence.attachment.activity_contract->allow_cancel) {
                        result.activity_completion = core::CompleteStageActivityInput{
                            snapshot.activity->session,
                            snapshot.activity->owner,
                            snapshot.activity->handle,
                            core::StageActivitySettlement::Cancelled,
                            {},
                            {},
                            {}};
                        occurrence.activity_settled = true;
                        clear_input();
                    }
                    return result;
                }
                if (occurrence.attachment.escape_behavior ==
                    core::StageControllerEscapeBehavior::ShellPause)
                    return result;
            }
        }
    }
    if (semantic_cancel) {
        result = route_action(snapshot, "cancel", down, gameplay_paused, issuer, base, read_only);
        // ControllerInput never implicitly opens the Shell if its callback returns false.
        if (snapshot.activity || m_preview_activity)
            result.consumed = true;
        return result;
    }
    std::vector<const core::MountedStageNode*> recipients;
    // Stage stack is bottom-to-top and nodes are parent-first. Reverse both
    // traversals so inner controllers and top overlays have first refusal.
    for (auto stage = snapshot.stages.rbegin(); stage != snapshot.stages.rend(); ++stage) {
        const bool admitted = admits_input(snapshot, *stage);
        for (auto node = stage->nodes.rbegin(); node != stage->nodes.rend(); ++node) {
            const auto found = m_occurrences.find(node->occurrence);
            if (found == m_occurrences.end())
                continue;
            auto& occurrence = found->second;
            if (occurrence.faulted || !occurrence.mounted || !admitted ||
                (gameplay_paused &&
                 occurrence.attachment.clock == core::LayoutClockDomain::Gameplay)) {
                occurrence.context->clear_input();
                continue;
            }
            if (escape && occurrence.attachment.escape_behavior !=
                              core::StageControllerEscapeBehavior::ControllerInput)
                continue;
            if (occurrence.context->set_key(key, down))
                recipients.push_back(&*node);
        }
    }
    auto samples = base;
    for (const auto* node : recipients) {
        auto found = m_occurrences.find(node->occurrence);
        if (found == m_occurrences.end())
            continue;
        samples.controllers = m_samples;
        auto consumed = invoke(found->second, *node, snapshot, samples, issuer, read_only,
                               down ? ControllerCallback::KeyDown : ControllerCallback::KeyUp,
                               lua_literal(core::stage_controller_key_name(key)), result);
        rebuild_samples(snapshot);
        if (result.terminal() || (consumed && (*consumed || escape))) {
            result.consumed = true;
            break;
        }
    }
    if ((snapshot.activity || m_preview_activity) && !escape)
        result.consumed = true;
    return result;
}

StageControllerFrameResult
StageControllerHost::route_action(const core::StageSnapshot& snapshot, std::string_view action,
                                  bool pressed, bool gameplay_paused,
                                  const runtime::RuntimeCapabilityIssuer& issuer,
                                  const core::StageEvaluationSamples& base, bool read_only)
{
    StageControllerFrameResult result;
    if (!m_project.has_input_action(action))
        return result;
    std::vector<const core::MountedStageNode*> recipients;
    for (auto stage = snapshot.stages.rbegin(); stage != snapshot.stages.rend(); ++stage) {
        const bool admitted = admits_input(snapshot, *stage);
        for (auto node = stage->nodes.rbegin(); node != stage->nodes.rend(); ++node) {
            const auto found = m_occurrences.find(node->occurrence);
            if (found == m_occurrences.end())
                continue;
            auto& occurrence = found->second;
            if (occurrence.faulted || !occurrence.mounted || !admitted ||
                (gameplay_paused &&
                 occurrence.attachment.clock == core::LayoutClockDomain::Gameplay)) {
                occurrence.context->clear_input();
                continue;
            }
            if (occurrence.context->set_action(action, pressed))
                recipients.push_back(&*node);
        }
    }
    auto samples = base;
    const auto args = lua_literal(action) + (pressed ? ", true" : ", false");
    for (const auto* node : recipients) {
        auto found = m_occurrences.find(node->occurrence);
        if (found == m_occurrences.end())
            continue;
        samples.controllers = m_samples;
        const auto consumed = invoke(found->second, *node, snapshot, samples, issuer, read_only,
                                     ControllerCallback::Action, args, result);
        rebuild_samples(snapshot);
        if (result.terminal() || (consumed && *consumed)) {
            result.consumed = true;
            break;
        }
    }
    return result;
}

StageControllerFrameResult
StageControllerHost::route_locked_pointer(const core::StageSnapshot& snapshot,
                                          const WorldPointerEvent& event, bool gameplay_paused,
                                          const runtime::RuntimeCapabilityIssuer& issuer,
                                          const core::StageEvaluationSamples& base, bool read_only)
{
    StageControllerFrameResult result;
    result.consumed = true;
    validate_pointer_lock(snapshot, gameplay_paused);
    deliver_pointer_lock_changes(snapshot, issuer, base, read_only, result);
    if (!m_lock || !m_lock->acquired || result.terminal())
        return result;
    std::string args = std::string("{locked=true,touch=false,primary=") +
                       (event.primary ? "true" : "false") +
                       ",secondary=" + (event.secondary ? "true" : "false");
    auto callback = ControllerCallback::PointerMove;
    switch (event.kind) {
    case WorldPointerEventKind::MouseMove:
        args += ",dx=" + lua_number(event.relative_motion.x) +
                ",dy=" + lua_number(event.relative_motion.y);
        break;
    case WorldPointerEventKind::MouseWheel:
        callback = ControllerCallback::Wheel;
        args += ",delta_x=" + lua_number(event.wheel_delta.x) +
                ",delta_y=" + lua_number(event.wheel_delta.y);
        break;
    case WorldPointerEventKind::MouseDown:
    case WorldPointerEventKind::MouseUp:
        if (!event.primary && !event.secondary)
            return result;
        callback = event.kind == WorldPointerEventKind::MouseDown ? ControllerCallback::PointerDown
                                                                  : ControllerCallback::PointerUp;
        break;
    default:
        return result;
    }
    args += '}';
    const auto owner = m_lock->owner;
    const auto found = m_occurrences.find(owner);
    if (found == m_occurrences.end())
        return result;
    for (const auto& stage : snapshot.stages) {
        const auto node =
            std::ranges::find(stage.nodes, owner, &core::MountedStageNode::occurrence);
        if (node == stage.nodes.end())
            continue;
        auto samples = base;
        samples.controllers = m_samples;
        (void)invoke(found->second, *node, snapshot, samples, issuer, read_only, callback, args,
                     result);
        rebuild_samples(snapshot);
        break;
    }
    return result;
}

StageControllerFrameResult StageControllerHost::route_pointer(
    const core::StageSnapshot& base_snapshot, const WorldPointerEvent& event,
    const std::optional<core::SpatialHitResult>& hit, bool gameplay_paused,
    const runtime::RuntimeCapabilityIssuer& issuer, const core::StageEvaluationSamples& base,
    bool read_only)
{
    if (event.locked)
        return route_locked_pointer(base_snapshot, event, gameplay_paused, issuer, base, read_only);
    const auto augmented = m_transients && !m_transients->empty()
                               ? std::optional{m_transients->compose(base_snapshot)}
                               : std::nullopt;
    const auto& snapshot = augmented ? *augmented : base_snapshot;
    StageControllerFrameResult result;
    result.consumed =
        (snapshot.activity.has_value() || m_preview_activity.has_value()) && event.admitted;
    if (!event.admitted || event.kind == WorldPointerEventKind::Cancel) {
        clear_input();
        return result;
    }
    const bool touch = event.kind == WorldPointerEventKind::TouchDown ||
                       event.kind == WorldPointerEventKind::TouchMove ||
                       event.kind == WorldPointerEventKind::TouchUp;
    if (!touch)
        update_pointer(snapshot, event.reference_position, gameplay_paused);
    const bool down = event.kind == WorldPointerEventKind::MouseDown ||
                      event.kind == WorldPointerEventKind::TouchDown;
    const bool up = event.kind == WorldPointerEventKind::MouseUp ||
                    event.kind == WorldPointerEventKind::TouchUp;
    if ((down || up) && !event.primary && !event.secondary)
        return result;
    const bool wheel = event.kind == WorldPointerEventKind::MouseWheel;
    const auto callback = wheel  ? ControllerCallback::Wheel
                          : down ? ControllerCallback::PointerDown
                          : up   ? ControllerCallback::PointerUp
                                 : ControllerCallback::PointerMove;
    const auto eligible = [&](const Occurrence& occurrence) {
        return occurrence.mounted && !occurrence.faulted &&
               (!gameplay_paused ||
                occurrence.attachment.clock != core::LayoutClockDomain::Gameplay);
    };
    const auto args = [&](const core::InputRegionId& region, core::StageOccurrenceId target) {
        auto result = "{x=" + lua_number(event.reference_position.x) +
                      ",y=" + lua_number(event.reference_position.y) +
                      ",region=" + lua_literal(region.text()) +
                      ",primary=" + (event.primary ? "true" : "false") +
                      ",secondary=" + (event.secondary ? "true" : "false") +
                      ",touch=" + (touch ? "true" : "false") + ",locked=false" +
                      ",node=__nt_controller_ctx:pointer_target()";
        if (wheel)
            result += ",delta_x=" + lua_number(event.wheel_delta.x) +
                      ",delta_y=" + lua_number(event.wheel_delta.y);
        if (hit && hit->node == target && hit->region == region) {
            result += ",local_position=" + lua_vector(hit->local_position);
            result += ",world_position=" + lua_vector(hit->world_position);
            if (hit->uv)
                result += ",uv={x=" + lua_number(hit->uv->x) + ",y=" + lua_number(hit->uv->y) + "}";
            if (hit->ray_distance)
                result += ",ray_distance=" + lua_number(*hit->ray_distance);
            if (hit->surface_normal)
                result += ",surface_normal=" + lua_vector(*hit->surface_normal);
        }
        return result + "}";
    };
    auto samples = base;
    samples.controllers = m_samples;
    if (m_capture) {
        if (m_capture->pointer_id != event.pointer_id || m_capture->touch != touch) {
            result.consumed = true;
            return result;
        }
        const auto capture = *m_capture;
        if (up && !touch && capture.primary != event.primary) {
            result.consumed = true;
            return result;
        }
        for (const auto& stage : snapshot.stages) {
            if (!admits_input(snapshot, stage))
                continue;
            const auto target = std::ranges::find_if(
                stage.nodes, [&](const auto& node) { return node.occurrence == capture.target; });
            const auto node = std::ranges::find_if(
                stage.nodes, [&](const auto& item) { return item.occurrence == capture.owner; });
            const auto found = m_occurrences.find(capture.owner);
            if (target == stage.nodes.end() || node == stage.nodes.end() ||
                found == m_occurrences.end() || !eligible(found->second))
                continue;
            if (!down) {
                found->second.context->set_pointer_target(capture.target);
                (void)invoke(found->second, *node, base_snapshot, samples, issuer, read_only,
                             callback, args(capture.region, capture.target), result);
            }
            if (up)
                m_capture.reset();
            result.consumed = true;
            rebuild_samples(snapshot);
            return result;
        }
        // A vanished or paused owner must not deliver the end of its press to Exploration.
        m_capture.reset();
        result.consumed = true;
        return result;
    }
    if (!hit) {
        result.consumed = snapshot.activity.has_value() || m_preview_activity.has_value();
        return result;
    }
    for (const auto& stage : snapshot.stages) {
        if (!admits_input(snapshot, stage))
            continue;
        auto target = std::ranges::find_if(
            stage.nodes, [&](const auto& node) { return node.occurrence == hit->node; });
        if (target == stage.nodes.end())
            continue;
        const auto region = std::ranges::find_if(target->attachments, [&](const auto& attachment) {
            const auto* input = std::get_if<core::InputRegion>(&attachment);
            return input && input->id == hit->region;
        });
        if (region == target->attachments.end())
            break;
        // Walk from the hit region's node toward the Stage root, not unrelated siblings.
        const auto* node = &*target;
        while (node) {
            const auto found = m_occurrences.find(node->occurrence);
            if (found != m_occurrences.end() && eligible(found->second)) {
                found->second.context->set_pointer_target(hit->node);
                auto consumed = invoke(found->second, *node, base_snapshot, samples, issuer,
                                       read_only, callback, args(hit->region, hit->node), result);
                rebuild_samples(snapshot);
                samples.controllers = m_samples;
                const bool requested_capture =
                    consumed.has_value() && down &&
                    found->second.context->capture_request() ==
                        script::StageControllerContext::CaptureRequest::Capture;
                if (result.terminal() || consumed.value_or(false) || requested_capture) {
                    if (requested_capture && !result.terminal())
                        m_capture = PointerCapture{node->occurrence, hit->node, hit->region,
                                                   event.pointer_id, touch,     event.primary};
                    result.consumed = true;
                    return result;
                }
            }
            if (!node->parent)
                break;
            const auto parent = std::ranges::find_if(
                stage.nodes, [&](const auto& item) { return item.occurrence == *node->parent; });
            node = parent == stage.nodes.end() ? nullptr : &*parent;
        }
        break;
    }
    return result;
}

} // namespace noveltea::host
