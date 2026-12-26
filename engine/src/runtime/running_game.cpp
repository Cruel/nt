#include "noveltea/core/deferred_video.hpp"
#include "noveltea/core/runtime_messages.hpp"
#include "noveltea/runtime/running_game.hpp"
#include "noveltea/runtime/runtime_ports.hpp"

#include <algorithm>
#include <type_traits>
#include <utility>

namespace noveltea::runtime {
namespace {

template<class> inline constexpr bool always_false = false;

void append_script_error(core::Diagnostics& diagnostics, const ScriptInvocationError& error,
                         std::string source_path)
{
    diagnostics.push_back(core::Diagnostic{.code = "runtime.lua_certification_failed",
                                           .message = error.message,
                                           .source_path = std::move(source_path)});
}

void certify_chunk(core::Diagnostics& diagnostics, ScriptCertificationPort& scripts,
                   std::string_view source, std::string path, bool expression = false)
{
    std::string chunk_source;
    if (expression) {
        chunk_source = "return ";
        chunk_source += source;
        source = chunk_source;
    }
    auto certified = scripts.certify_source(source, path);
    if (!certified)
        append_script_error(diagnostics, certified.error(), std::move(path));
}

void certify_asset(core::Diagnostics& diagnostics, ScriptCertificationPort& scripts,
                   std::string_view logical_path, std::string path)
{
    std::string namespaced_path;
    if (logical_path.find(":/") == std::string_view::npos) {
        namespaced_path = "project:/";
        namespaced_path += logical_path;
        logical_path = namespaced_path;
    }
    auto certified = scripts.certify_asset_source(logical_path);
    if (!certified)
        append_script_error(diagnostics, certified.error(), std::move(path));
}

void certify_condition(core::Diagnostics& diagnostics, ScriptCertificationPort& scripts,
                       const core::Condition& condition, const std::string& path)
{
    if (const auto* lua = std::get_if<core::LuaPredicate>(&condition.value))
        certify_chunk(diagnostics, scripts, lua->source, path, true);
    else if (const auto* all = std::get_if<core::AllCondition>(&condition.value)) {
        for (std::size_t index = 0; index < all->conditions.size(); ++index)
            certify_condition(diagnostics, scripts, all->conditions[index],
                              path + "/conditions/" + std::to_string(index));
    } else if (const auto* any = std::get_if<core::AnyCondition>(&condition.value)) {
        for (std::size_t index = 0; index < any->conditions.size(); ++index)
            certify_condition(diagnostics, scripts, any->conditions[index],
                              path + "/conditions/" + std::to_string(index));
    } else if (const auto* not_condition = std::get_if<core::NotCondition>(&condition.value)) {
        if (!not_condition->condition.empty())
            certify_condition(diagnostics, scripts, not_condition->condition.front(),
                              path + "/condition");
    }
}

void certify_text(core::Diagnostics& diagnostics, ScriptCertificationPort& scripts,
                  const core::TextContent& text, const std::string& path)
{
    if (const auto* lua = std::get_if<core::LuaTextExpression>(&text.source))
        certify_chunk(diagnostics, scripts, lua->source, path);
}

void certify_gameplay_commands(core::Diagnostics& diagnostics, ScriptCertificationPort& scripts,
                               const std::vector<core::GameplayCommand>& commands,
                               const std::string& path)
{
    const auto certify_command = [&](const auto& self, const core::GameplayCommand& command,
                                     const std::string& command_path) -> void {
        std::visit(
            [&](const auto& value) {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, core::RunLuaCommand>)
                    certify_chunk(diagnostics, scripts, value.source, command_path + "/source");
                else if constexpr (std::is_same_v<T, core::NotifyCommand>)
                    certify_text(diagnostics, scripts, value.message, command_path + "/message");
                else if constexpr (std::is_same_v<T, core::IfGameplayCommand>) {
                    certify_condition(diagnostics, scripts, value.condition,
                                      command_path + "/condition");
                    for (std::size_t index = 0; index < value.then_commands.size(); ++index)
                        self(self, value.then_commands[index],
                             command_path + "/then/" + std::to_string(index));
                    for (std::size_t index = 0; index < value.else_commands.size(); ++index)
                        self(self, value.else_commands[index],
                             command_path + "/else/" + std::to_string(index));
                }
            },
            command.value);
    };
    for (std::size_t index = 0; index < commands.size(); ++index)
        certify_command(certify_command, commands[index], path + "/" + std::to_string(index));
}

void certify_interaction_program(core::Diagnostics& diagnostics, ScriptCertificationPort& scripts,
                                 const core::compiled::InteractionProgram& program,
                                 const std::string& path)
{
    certify_gameplay_commands(diagnostics, scripts, program.instructions, path + "/instructions");
}

} // namespace

RuntimeSessionCandidate::RuntimeSessionCandidate(ScriptInvocationPort* scripts,
                                                 std::unique_ptr<RuntimeSession> session,
                                                 RuntimeDispatchResult initial_result,
                                                 core::PersistableValue startup_context,
                                                 core::TypedSaveSlotStore* saves) noexcept
    : m_scripts(scripts), m_session(std::move(session)),
      m_initial_result(std::move(initial_result)), m_startup_context(std::move(startup_context)),
      m_saves(saves)
{
}

RuntimeSessionCandidate::~RuntimeSessionCandidate() = default;

core::Diagnostics certify_compiled_project_lua(const core::CompiledProject& project,
                                               ScriptCertificationPort& scripts)
{
    core::Diagnostics diagnostics;
    for (std::size_t index = 0; index < project.scripts().size(); ++index) {
        const auto& script = project.scripts()[index];
        if (const auto* inline_source =
                std::get_if<core::compiled::InlineLuaSource>(&script.source))
            certify_chunk(diagnostics, scripts, inline_source->source,
                          "/resources/scripts/" + std::to_string(index) + "/source/inline");
        else if (const auto* file_source =
                     std::get_if<core::compiled::ProjectFileScriptSource>(&script.source)) {
            certify_asset(diagnostics, scripts, file_source->path,
                          "/resources/scripts/" + std::to_string(index) + "/source/path");
        }
    }

    for (std::size_t index = 0; index < project.layouts().size(); ++index) {
        const auto& layout = project.layouts()[index];
        if (!layout.script_enabled)
            continue;
        if (const auto* inline_source =
                std::get_if<core::compiled::InlineLayoutSource>(&layout.lua))
            certify_chunk(diagnostics, scripts, inline_source->text,
                          "/resources/layouts/" + std::to_string(index) + "/lua/inline");
        else if (const auto* asset_source =
                     std::get_if<core::compiled::AssetLayoutSource>(&layout.lua)) {
            const auto* asset = project.find_asset(asset_source->asset);
            if (asset)
                certify_asset(diagnostics, scripts, asset->path,
                              "/resources/layouts/" + std::to_string(index) + "/lua/asset");
        }
    }

    for (std::size_t room_index = 0; room_index < project.rooms().size(); ++room_index) {
        const auto& room = project.rooms()[room_index];
        const auto base = "/definitions/rooms/" + std::to_string(room_index);
        certify_text(diagnostics, scripts, room.description, base + "/description");
        certify_condition(diagnostics, scripts, room.lifecycle.can_enter,
                          base + "/lifecycle/canEnter");
        certify_condition(diagnostics, scripts, room.lifecycle.can_leave,
                          base + "/lifecycle/canLeave");
        certify_gameplay_commands(diagnostics, scripts, room.lifecycle.before_enter,
                                  base + "/lifecycle/beforeEnter");
        certify_gameplay_commands(diagnostics, scripts, room.lifecycle.after_enter,
                                  base + "/lifecycle/afterEnter");
        certify_gameplay_commands(diagnostics, scripts, room.lifecycle.before_leave,
                                  base + "/lifecycle/beforeLeave");
        certify_gameplay_commands(diagnostics, scripts, room.lifecycle.after_leave,
                                  base + "/lifecycle/afterLeave");
        certify_gameplay_commands(diagnostics, scripts, room.lifecycle.on_enter_rejected,
                                  base + "/lifecycle/onEnterRejected");
        certify_gameplay_commands(diagnostics, scripts, room.lifecycle.on_leave_rejected,
                                  base + "/lifecycle/onLeaveRejected");
        for (std::size_t placement_index = 0; placement_index < room.placements.size();
             ++placement_index) {
            const auto& placement = room.placements[placement_index];
            if (placement.presentation.label)
                certify_text(diagnostics, scripts, *placement.presentation.label,
                             base + "/placements/" + std::to_string(placement_index) +
                                 "/presentation/label");
        }
        for (std::size_t exit_index = 0; exit_index < room.exits.size(); ++exit_index) {
            certify_condition(diagnostics, scripts, room.exits[exit_index].condition,
                              base + "/exits/" + std::to_string(exit_index) + "/condition");
            certify_text(diagnostics, scripts, room.exits[exit_index].label,
                         base + "/exits/" + std::to_string(exit_index) + "/label");
            certify_gameplay_commands(diagnostics, scripts, room.exits[exit_index].on_rejected,
                                      base + "/exits/" + std::to_string(exit_index) +
                                          "/onRejected");
        }
    }

    for (std::size_t verb_index = 0; verb_index < project.verbs().size(); ++verb_index) {
        const auto& verb = project.verbs()[verb_index];
        const auto base = "/definitions/verbs/" + std::to_string(verb_index);
        certify_text(diagnostics, scripts, verb.action_text, base + "/actionText");
        certify_condition(diagnostics, scripts, verb.availability, base + "/availability");
        certify_interaction_program(diagnostics, scripts, verb.default_program,
                                    base + "/defaultProgram");
    }

    for (std::size_t interaction_index = 0; interaction_index < project.interactions().size();
         ++interaction_index) {
        const auto& interaction = project.interactions()[interaction_index];
        const auto base = "/definitions/interactions/" + std::to_string(interaction_index);
        for (std::size_t rule_index = 0; rule_index < interaction.rules.size(); ++rule_index) {
            const auto& rule = interaction.rules[rule_index];
            certify_condition(diagnostics, scripts, rule.guard,
                              base + "/rules/" + std::to_string(rule_index) + "/guard");
            certify_interaction_program(diagnostics, scripts, rule.program,
                                        base + "/rules/" + std::to_string(rule_index) + "/program");
        }
    }

    for (std::size_t map_index = 0; map_index < project.maps().size(); ++map_index) {
        const auto& map = project.maps()[map_index];
        const auto base = "/definitions/maps/" + std::to_string(map_index);
        for (std::size_t location_index = 0; location_index < map.locations.size();
             ++location_index) {
            if (map.locations[location_index].label)
                certify_text(diagnostics, scripts, *map.locations[location_index].label,
                             base + "/locations/" + std::to_string(location_index) + "/label");
        }
        if (map.presentation.title)
            certify_text(diagnostics, scripts, *map.presentation.title,
                         base + "/presentation/title");
    }

    for (std::size_t scene_index = 0; scene_index < project.scenes().size(); ++scene_index) {
        const auto& scene = project.scenes()[scene_index];
        const auto base = "/definitions/scenes/" + std::to_string(scene_index) + "/program";
        for (std::size_t instruction_index = 0;
             instruction_index < scene.program.instructions.size(); ++instruction_index) {
            std::visit(
                [&](const auto& instruction) {
                    using T = std::decay_t<decltype(instruction)>;
                    const auto path = base + "/instructions/" + std::to_string(instruction_index);
                    if (instruction.condition)
                        certify_condition(diagnostics, scripts, *instruction.condition,
                                          path + "/condition");
                    if constexpr (std::is_same_v<T, core::compiled::RunLuaSceneInstruction>)
                        certify_chunk(diagnostics, scripts, instruction.source, path + "/source");
                    else if constexpr (std::is_same_v<T, core::compiled::ShowTextInstruction>)
                        certify_text(diagnostics, scripts, instruction.text, path + "/text");
                    else if constexpr (std::is_same_v<T,
                                                      core::compiled::ConditionalBranchInstruction>)
                        for (std::size_t i = 0; i < instruction.branches.size(); ++i)
                            certify_condition(
                                diagnostics, scripts, instruction.branches[i].condition,
                                path + "/branches/" + std::to_string(i) + "/condition");
                    else if constexpr (std::is_same_v<T, core::compiled::ChoiceSceneInstruction>) {
                        if (instruction.prompt)
                            certify_text(diagnostics, scripts, *instruction.prompt,
                                         path + "/prompt");
                        for (std::size_t i = 0; i < instruction.options.size(); ++i) {
                            const auto& option = instruction.options[i];
                            if (option.condition)
                                certify_condition(diagnostics, scripts, *option.condition,
                                                  path + "/options/" + std::to_string(i) +
                                                      "/condition");
                            certify_text(diagnostics, scripts, option.label,
                                         path + "/options/" + std::to_string(i) + "/label");
                            certify_gameplay_commands(diagnostics, scripts, option.effects,
                                                      path + "/options/" + std::to_string(i) +
                                                          "/effects");
                        }
                    }
                },
                scene.program.instructions[instruction_index]);
        }
    }

    for (std::size_t dialogue_index = 0; dialogue_index < project.dialogues().size();
         ++dialogue_index) {
        const auto& dialogue = project.dialogues()[dialogue_index];
        const auto base = "/definitions/dialogues/" + std::to_string(dialogue_index) + "/program";
        for (std::size_t block_index = 0; block_index < dialogue.program.blocks.size();
             ++block_index) {
            if (const auto* sequence = std::get_if<core::compiled::DialogueSequenceBlock>(
                    &dialogue.program.blocks[block_index])) {
                for (std::size_t segment_index = 0; segment_index < sequence->segments.size();
                     ++segment_index) {
                    const auto path = base + "/blocks/" + std::to_string(block_index) +
                                      "/segments/" + std::to_string(segment_index);
                    std::visit(
                        [&](const auto& segment) {
                            using T = std::decay_t<decltype(segment)>;
                            if (segment.condition)
                                certify_condition(diagnostics, scripts, *segment.condition,
                                                  path + "/condition");
                            if constexpr (std::is_same_v<T, core::compiled::DialogueRunLuaSegment>)
                                certify_chunk(diagnostics, scripts, segment.source,
                                              path + "/source");
                            else if constexpr (std::is_same_v<
                                                   T, core::compiled::DialogueLineSegment>) {
                                certify_text(diagnostics, scripts, segment.text, path + "/text");
                                certify_gameplay_commands(diagnostics, scripts, segment.effects,
                                                          path + "/effects");
                            }
                        },
                        sequence->segments[segment_index]);
                }
            }
        }
        for (std::size_t edge_index = 0; edge_index < dialogue.program.edges.size(); ++edge_index) {
            if (const auto* choice = std::get_if<core::compiled::DialogueChoiceEdge>(
                    &dialogue.program.edges[edge_index])) {
                const auto path = base + "/edges/" + std::to_string(edge_index);
                if (choice->condition)
                    certify_condition(diagnostics, scripts, *choice->condition,
                                      path + "/condition");
                certify_text(diagnostics, scripts, choice->label, path + "/label");
                certify_gameplay_commands(diagnostics, scripts, choice->effects, path + "/effects");
            }
        }
    }
    return diagnostics;
}

RunningGame::RunningGame(core::LoadedCompiledPackage package) noexcept
    : m_package(std::move(package))
{
}

RunningGame::~RunningGame() = default;

RuntimeSession::MotionDurationLookup RunningGame::motion_duration_lookup() const
{
    return [this](const core::AnimationId& animation_id, const core::AnimationMotionId& motion_id,
                  std::string_view locale) -> std::optional<std::uint64_t> {
        const auto* animation = m_package.project().find_animation(animation_id);
        if (!animation)
            return std::nullopt;
        const auto motion = std::ranges::find_if(
            animation->motions, [&](const auto& value) { return value.id == motion_id; });
        if (motion == animation->motions.end() ||
            motion->kind != core::compiled::AnimationMotionKind::Video || !motion->video)
            return std::nullopt;
        const auto* resolved_asset = m_package.project().resolve_asset(*motion->video, locale);
        const core::AssetId& video_asset = resolved_asset ? resolved_asset->id : *motion->video;
        const auto* prepared = m_package.prepared_media().find_video(video_asset);
        if (!prepared) {
            if (m_package.allow_deferred_videos()) {
                if (const auto* placeholder = m_package.find_placeholder_video(video_asset)) {
                    const auto resolved = core::resolve_placeholder_video_motion(
                        *placeholder, motion->source_range, motion->frame_sampling);
                    return resolved ? core::prepared_video_duration_ms(*resolved) : std::nullopt;
                }
                return core::deferred_video_duration_ms;
            }
            return std::nullopt;
        }
        const auto resolved = core::resolve_prepared_video_motion(*prepared, motion->source_range,
                                                                  motion->frame_sampling);
        return resolved ? core::prepared_video_duration_ms(*resolved) : std::nullopt;
    };
}

RuntimeSession::VideoDurationLookup RunningGame::video_duration_lookup() const
{
    return [this](const core::AssetId& asset_id,
                  std::string_view locale) -> std::optional<std::uint64_t> {
        const auto* resolved_asset = m_package.project().resolve_asset(asset_id, locale);
        const core::AssetId& video_asset = resolved_asset ? resolved_asset->id : asset_id;
        const auto* prepared = m_package.prepared_media().find_video(video_asset);
        if (!prepared) {
            if (m_package.allow_deferred_videos()) {
                if (const auto* placeholder = m_package.find_placeholder_video(video_asset))
                    return core::placeholder_video_duration_ms(*placeholder);
                return core::deferred_video_duration_ms;
            }
            return std::nullopt;
        }
        return core::prepared_video_duration_ms(*prepared);
    };
}

core::Result<void, core::Diagnostics> RunningGame::install_prepared_video(core::PreparedVideo video)
{
    return m_package.install_prepared_video(std::move(video));
}

core::Result<void, core::Diagnostics>
RunningGame::install_placeholder_video(core::PlaceholderVideo placeholder)
{
    return m_package.install_placeholder_video(std::move(placeholder));
}

const std::vector<core::PlaceholderVideo>& RunningGame::placeholder_videos() const noexcept
{
    return m_package.placeholder_videos();
}

core::Result<std::unique_ptr<RunningGame>, core::Diagnostics>
RunningGame::create(core::LoadedCompiledPackage package, ScriptCertificationPort& script_certifier,
                    ScriptInvocationPort& scripts, PresentationModelPort& presentation_model,
                    PresentationRuntimePort& presentation, core::TypedSaveSlotStore& saves,
                    std::string runtime_locale, core::PersistableValue startup_context,
                    RuntimeProfileContext profile, RuntimeBudgetConfiguration runtime_budget)
{
    auto lua_diagnostics = certify_compiled_project_lua(package.project(), script_certifier);
    if (!lua_diagnostics.empty())
        return core::Result<std::unique_ptr<RunningGame>, core::Diagnostics>::failure(
            std::move(lua_diagnostics));

    script_certifier.set_startup_context(startup_context);
    auto prepared_scripts = script_certifier.prepare_project_modules(package.project());
    if (!prepared_scripts) {
        return core::Result<std::unique_ptr<RunningGame>, core::Diagnostics>::failure(
            core::Diagnostics{core::Diagnostic{.code = "runtime.project_script_module_failed",
                                               .message = prepared_scripts.error().message,
                                               .source_path = prepared_scripts.error().chunk}});
    }
    auto bootstrapped = script_certifier.run_project_bootstrap();
    if (!bootstrapped) {
        return core::Result<std::unique_ptr<RunningGame>, core::Diagnostics>::failure(
            core::Diagnostics{core::Diagnostic{.code = "runtime.project_bootstrap_failed",
                                               .message = bootstrapped.error().message,
                                               .source_path = bootstrapped.error().chunk}});
    }
    auto frozen_hooks = script_certifier.freeze_project_hooks();
    if (!frozen_hooks) {
        return core::Result<std::unique_ptr<RunningGame>, core::Diagnostics>::failure(
            core::Diagnostics{core::Diagnostic{.code = "runtime.project_hook_registry_failed",
                                               .message = frozen_hooks.error().message,
                                               .source_path = frozen_hooks.error().chunk}});
    }

    if (runtime_locale.empty())
        runtime_locale = package.project().localization().default_locale;

    auto runtime = std::unique_ptr<RunningGame>(new RunningGame(std::move(package)));
    runtime->m_scripts = &scripts;
    runtime->m_presentation_model = &presentation_model;
    runtime->m_saves = &saves;
    runtime->m_runtime_locale = runtime_locale;
    runtime->m_startup_context = std::move(startup_context);
    runtime->m_runtime_budget = runtime_budget;
    auto session = RuntimeSession::create(runtime->m_package.project(), scripts, presentation_model,
                                          presentation, saves, std::move(runtime_locale),
                                          runtime_budget, runtime->motion_duration_lookup(),
                                          std::move(profile), runtime->video_duration_lookup());
    if (!session)
        return core::Result<std::unique_ptr<RunningGame>, core::Diagnostics>::failure(
            std::move(session).error());
    runtime->m_session = std::move(*session.value_if());
    return core::Result<std::unique_ptr<RunningGame>, core::Diagnostics>::success(
        std::move(runtime));
}

core::Result<std::unique_ptr<RuntimeSessionCandidate>, core::Diagnostics>
RunningGame::prepare_reset_candidate(const core::ResetRuntimeInput& reset,
                                     ScriptInvocationPort& scripts,
                                     PresentationRuntimePort& presentation)
{
    if (m_presentation_model == nullptr || m_saves == nullptr) {
        return core::Result<std::unique_ptr<RuntimeSessionCandidate>, core::Diagnostics>::failure(
            {{.code = "runtime.running_game_dependencies_missing",
              .message = "Running game cannot construct a reset candidate"}});
    }

    auto session = RuntimeSession::create(
        m_package.project(), scripts, *m_presentation_model, presentation, *m_saves,
        m_runtime_locale, m_runtime_budget, motion_duration_lookup(),
        m_session->replacement_profile_context(), video_duration_lookup());
    if (!session)
        return core::Result<std::unique_ptr<RuntimeSessionCandidate>, core::Diagnostics>::failure(
            std::move(session).error());
    // Returning to Title must leave the entrypoint unexecuted, just as a
    // Profile switch does. Start will execute it once when the player accepts.
    auto initial = reset.show_title ? (*session.value_if())->publish_initial_state()
                                    : (*session.value_if())->dispatch(core::StartRuntimeInput{});
    if (!initial.diagnostics.empty() || initial.disposition == RuntimeInputDisposition::Failed ||
        !initial.publication) {
        auto diagnostics = std::move(initial.diagnostics);
        if (diagnostics.empty()) {
            diagnostics.push_back(
                {.code = "runtime.reset_candidate_start_failed",
                 .message = "Reset candidate did not publish a settled entrypoint"});
        }
        return core::Result<std::unique_ptr<RuntimeSessionCandidate>, core::Diagnostics>::failure(
            std::move(diagnostics));
    }

    return core::Result<std::unique_ptr<RuntimeSessionCandidate>, core::Diagnostics>::success(
        std::unique_ptr<RuntimeSessionCandidate>(new RuntimeSessionCandidate(
            &scripts, std::move(*session.value_if()), std::move(initial), reset.startup_context)));
}

core::Result<std::unique_ptr<RuntimeSessionCandidate>, core::Diagnostics>
RunningGame::prepare_load_candidate(core::TypedSaveSlotId slot, ScriptInvocationPort& scripts,
                                    PresentationRuntimePort& presentation)
{
    if (m_presentation_model == nullptr || m_saves == nullptr) {
        return core::Result<std::unique_ptr<RuntimeSessionCandidate>, core::Diagnostics>::failure(
            {{.code = "runtime.running_game_dependencies_missing",
              .message = "Running game cannot construct a load candidate"}});
    }

    auto session = RuntimeSession::restore(
        m_package.project(), scripts, *m_presentation_model, presentation, *m_saves, slot,
        m_runtime_locale, m_runtime_budget, motion_duration_lookup(),
        m_session->replacement_profile_context(), video_duration_lookup());
    if (!session)
        return core::Result<std::unique_ptr<RuntimeSessionCandidate>, core::Diagnostics>::failure(
            std::move(session).error());
    auto initial = (*session.value_if())->publish_initial_state();
    // Warnings, such as a movie whose media is gone, must not make a save unloadable.
    const bool has_error = std::ranges::any_of(initial.diagnostics, [](const auto& diagnostic) {
        return diagnostic.severity >= core::ErrorSeverity::Error;
    });
    if (has_error || initial.disposition == RuntimeInputDisposition::Failed ||
        !initial.publication) {
        auto diagnostics = std::move(initial.diagnostics);
        if (diagnostics.empty()) {
            diagnostics.push_back({.code = "runtime.load_candidate_publication_failed",
                                   .message = "Load candidate did not publish restored state"});
        }
        return core::Result<std::unique_ptr<RuntimeSessionCandidate>, core::Diagnostics>::failure(
            std::move(diagnostics));
    }
    initial.events.emplace_back(SaveOutcomeEvent{
        core::SaveOutcome{slot, core::SaveOutcomeStatus::Loaded, slot.is_autosave()}});

    return core::Result<std::unique_ptr<RuntimeSessionCandidate>, core::Diagnostics>::success(
        std::unique_ptr<RuntimeSessionCandidate>(new RuntimeSessionCandidate(
            &scripts, std::move(*session.value_if()), std::move(initial), m_startup_context)));
}

core::Result<std::unique_ptr<RuntimeSessionCandidate>, core::Diagnostics>
RunningGame::prepare_rollback_candidate(const core::RuntimeInputMessage& input,
                                        ScriptInvocationPort& scripts,
                                        PresentationRuntimePort& presentation)
{
    const auto* target = m_session->rollback_target(input);
    if (!target || !m_saves)
        return core::Result<std::unique_ptr<RuntimeSessionCandidate>, core::Diagnostics>::failure(
            {{.code = "rollback.target_unavailable",
              .message = "Rollback target is unavailable at the current runtime boundary."}});
    auto session =
        m_session->prepare_rollback_candidate(target->id, scripts, presentation, *m_saves);
    if (!session)
        return core::Result<std::unique_ptr<RuntimeSessionCandidate>, core::Diagnostics>::failure(
            std::move(session).error());
    auto initial = (*session.value_if())->publish_initial_state();
    if (initial.disposition == RuntimeInputDisposition::Failed || !initial.publication) {
        auto diagnostics = std::move(initial.diagnostics);
        if (diagnostics.empty())
            diagnostics.push_back(
                {.code = "rollback.candidate_publication_failed",
                 .message = "Rollback candidate did not publish restored state."});
        return core::Result<std::unique_ptr<RuntimeSessionCandidate>, core::Diagnostics>::failure(
            std::move(diagnostics));
    }
    return core::Result<std::unique_ptr<RuntimeSessionCandidate>, core::Diagnostics>::success(
        std::unique_ptr<RuntimeSessionCandidate>(new RuntimeSessionCandidate(
            &scripts, std::move(*session.value_if()), std::move(initial), m_startup_context)));
}

core::Result<std::unique_ptr<RuntimeSessionCandidate>, core::Diagnostics>
RunningGame::prepare_profile_title_candidate(ScriptInvocationPort& scripts,
                                             PresentationRuntimePort& presentation,
                                             core::TypedSaveSlotStore& saves,
                                             RuntimeProfileContext profile, std::string locale)
{
    // Do not execute the entrypoint under Title. The newly selected profile
    // must not earn unlocks, seen credit or autosaves until Start.
    auto session = RuntimeSession::create(
        m_package.project(), scripts, *m_presentation_model, presentation, saves, std::move(locale),
        m_runtime_budget, motion_duration_lookup(), std::move(profile), video_duration_lookup());
    if (!session)
        return core::Result<std::unique_ptr<RuntimeSessionCandidate>, core::Diagnostics>::failure(
            std::move(session).error());
    return core::Result<std::unique_ptr<RuntimeSessionCandidate>, core::Diagnostics>::success(
        std::unique_ptr<RuntimeSessionCandidate>(new RuntimeSessionCandidate(
            &scripts, std::move(*session.value_if()), {},
            core::PersistableValue{core::PersistableValue::Object{}}, &saves)));
}

core::Result<void, core::Diagnostics>
RunningGame::install_locale_catalog(core::compiled::LocalizationCatalog catalog)
{
    auto installed = m_package.install_runtime_localization_catalog(std::move(catalog));
    if (installed && m_scripts)
        m_scripts->synchronize_runtime_localization(m_package.project().localization());
    return installed;
}

void RunningGame::retain_locale_catalogs(std::string_view active_locale)
{
    m_package.retain_runtime_localization_catalogs(active_locale);
    if (m_scripts)
        m_scripts->synchronize_runtime_localization(m_package.project().localization());
}

RuntimeDispatchResult RunningGame::commit_locale(std::string locale)
{
    auto result = m_session->commit_locale(locale);
    if (result.disposition == RuntimeInputDisposition::Handled && result.diagnostics.empty())
        m_runtime_locale = std::move(locale);
    return result;
}

RuntimeDispatchResult RunningGame::reconcile_committed_locale_cues()
{
    return m_session->reconcile_committed_locale_cues();
}

std::unique_ptr<RuntimeSessionCandidate>
RunningGame::commit_candidate(std::unique_ptr<RuntimeSessionCandidate> candidate) noexcept
{
    if (!candidate)
        return nullptr;
    auto previous = std::unique_ptr<RuntimeSessionCandidate>(new RuntimeSessionCandidate(
        m_scripts, std::move(m_session), {}, m_startup_context, m_saves));
    m_scripts = candidate->m_scripts;
    m_session = std::move(candidate->m_session);
    m_runtime_locale = m_session->runtime_locale();
    m_startup_context = std::move(candidate->m_startup_context);
    if (candidate->m_saves)
        m_saves = candidate->m_saves;
    return previous;
}

} // namespace noveltea::runtime
