#include "internal.hpp"

namespace noveltea::core::save_state_codec {
namespace {

std::optional<double> decode_finite_number(Decoder& d, const jsoncons::json& value,
                                           std::string_view pointer)
{
    auto result = json_access::get<double>(value);
    if (!result || !std::isfinite(*result)) {
        d.error(k_type, "Expected a finite number.", std::string(pointer));
        return std::nullopt;
    }
    return result;
}

std::string_view room_entry_cause_name(RoomEntryCause cause) noexcept
{
    switch (cause) {
    case RoomEntryCause::Entrypoint:
        return "entrypoint";
    case RoomEntryCause::NavigationAttempt:
        return "navigation-attempt";
    case RoomEntryCause::DirectedRoomChange:
        return "directed-room-change";
    }
    return "directed-room-change";
}

std::optional<RoomEntryCause> decode_room_entry_cause(Decoder& d, const jsoncons::json& value,
                                                      std::string_view pointer)
{
    auto name = d.string(value, pointer);
    if (!name)
        return std::nullopt;
    if (*name == "entrypoint")
        return RoomEntryCause::Entrypoint;
    if (*name == "navigation-attempt")
        return RoomEntryCause::NavigationAttempt;
    if (*name == "directed-room-change")
        return RoomEntryCause::DirectedRoomChange;
    d.error(k_variant, "Unknown Room entry cause '" + *name + "'.", std::string(pointer));
    return std::nullopt;
}

std::optional<RoomTransitionKind>
decode_room_transition_kind(Decoder& d, const jsoncons::json& value, std::string_view pointer)
{
    auto name = d.string(value, pointer);
    if (!name)
        return std::nullopt;
    if (*name == "navigation-attempt")
        return RoomTransitionKind::NavigationAttempt;
    if (*name == "directed-room-change")
        return RoomTransitionKind::DirectedRoomChange;
    d.error(k_variant, "Unknown Room transition kind '" + *name + "'.", std::string(pointer));
    return std::nullopt;
}

jsoncons::json encode_room_context(const std::optional<RoomVisitContext>& context)
{
    if (!context)
        return jsoncons::json::null();
    jsoncons::json entry_exit = jsoncons::json::null();
    if (context->entry_exit)
        entry_exit = jsoncons::json::object({{"room", context->entry_exit->room.text()},
                                             {"exit", context->entry_exit->exit_id.text()}});
    return jsoncons::json::object(
        {{"room", context->room.text()},
         {"sourceRoom", context->source_room ? jsoncons::json(context->source_room->text())
                                             : jsoncons::json::null()},
         {"entryExit", std::move(entry_exit)},
         {"entryCause", room_entry_cause_name(context->entry_cause)},
         {"entrySequence", context->entry_sequence},
         {"visitIndex", context->visit_index}});
}

std::optional<std::optional<RoomVisitContext>>
decode_room_context(Decoder& d, const jsoncons::json& value, std::string_view pointer)
{
    if (value.is_null())
        return std::optional<RoomVisitContext>{};
    if (!d.object(value, pointer,
                  {"room", "sourceRoom", "entryExit", "entryCause", "entrySequence", "visitIndex"}))
        return std::nullopt;
    const auto* room = d.member(value, "room", pointer);
    const auto* source = d.member(value, "sourceRoom", pointer);
    const auto* entry = d.member(value, "entryExit", pointer);
    const auto* cause = d.member(value, "entryCause", pointer);
    const auto* sequence = d.member(value, "entrySequence", pointer);
    const auto* visit = d.member(value, "visitIndex", pointer);
    auto room_id = room ? d.id<RoomId>(*room, child(pointer, "room")) : std::nullopt;
    auto source_id = source ? d.optional_id<RoomId>(*source, child(pointer, "sourceRoom"))
                            : Decoder::OptionalId<RoomId>{};
    std::optional<compiled::RoomExitRef> entry_exit;
    bool entry_ok = entry != nullptr;
    if (entry && !entry->is_null()) {
        const auto entry_pointer = child(pointer, "entryExit");
        if (d.object(*entry, entry_pointer, {"room", "exit"})) {
            const auto* exit_room = d.member(*entry, "room", entry_pointer);
            const auto* exit_id = d.member(*entry, "exit", entry_pointer);
            auto parsed_room =
                exit_room ? d.id<RoomId>(*exit_room, child(entry_pointer, "room")) : std::nullopt;
            auto parsed_exit =
                exit_id ? d.id<RoomExitId>(*exit_id, child(entry_pointer, "exit")) : std::nullopt;
            entry_ok = parsed_room.has_value() && parsed_exit.has_value();
            if (entry_ok)
                entry_exit =
                    compiled::RoomExitRef{std::move(*parsed_room), std::move(*parsed_exit)};
        } else {
            entry_ok = false;
        }
    }
    auto parsed_cause =
        cause ? decode_room_entry_cause(d, *cause, child(pointer, "entryCause")) : std::nullopt;
    auto parsed_sequence =
        sequence
            ? d.unsigned_integer<std::uint64_t>(*sequence, child(pointer, "entrySequence"), true)
            : std::nullopt;
    auto parsed_visit =
        visit ? d.unsigned_integer<std::uint64_t>(*visit, child(pointer, "visitIndex"), true)
              : std::nullopt;
    if (!room_id || !source_id || !entry_ok || !parsed_cause || !parsed_sequence || !parsed_visit)
        return std::nullopt;
    return std::optional<RoomVisitContext>{
        RoomVisitContext{std::move(*room_id), std::move(source_id.value), std::move(entry_exit),
                         *parsed_cause, *parsed_sequence, *parsed_visit}};
}

} // namespace

jsoncons::json encode_destination(const ReturnDestination& destination)
{
    return std::visit(
        [](const auto& value) -> jsoncons::json {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, CallerDestination>)
                return jsoncons::json::object({{"kind", "caller"}});
            else if constexpr (std::is_same_v<T, ResumeRoomDestination>)
                return jsoncons::json::object(
                    {{"kind", "resume-room"}, {"room", value.room.text()}});
            else
                return jsoncons::json::object({{"kind", "none"}});
        },
        destination);
}

std::optional<ReturnDestination> decode_destination(Decoder& d, const jsoncons::json& value,
                                                    std::string_view pointer)
{
    if (!value.is_object()) {
        d.error(k_type, "Expected a destination object.", std::string(pointer));
        return std::nullopt;
    }
    const auto* kind = d.member(value, "kind", pointer);
    auto name = kind ? d.string(*kind, child(pointer, "kind")) : std::nullopt;
    if (!name)
        return std::nullopt;
    if (*name == "caller") {
        d.object(value, pointer, {"kind"});
        return CallerDestination{};
    }
    if (*name == "none") {
        d.object(value, pointer, {"kind"});
        return NoReturnDestination{};
    }
    if (*name == "resume-room") {
        d.object(value, pointer, {"kind", "room"});
        const auto* room = d.member(value, "room", pointer);
        auto result = room ? d.id<RoomId>(*room, child(pointer, "room")) : std::nullopt;
        return result ? std::optional<ReturnDestination>(ResumeRoomDestination{std::move(*result)})
                      : std::nullopt;
    }
    d.error(k_variant, "Unknown return destination '" + *name + "'.", child(pointer, "kind"));
    return std::nullopt;
}

// Frame encoding keeps every live cursor variant explicit. This is intentionally not a generic
// object serializer: all discriminants remain closed and all IDs retain their field type.
jsoncons::json encode_scene_position(const SceneFramePosition& position)
{
    jsoncons::json substate;
    std::visit(
        [&substate](const auto& value) {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, SceneStepReady>)
                substate = jsoncons::json::object({{"kind", "ready"}});
            else if constexpr (std::is_same_v<T, SceneInstructionCompletionPosition>) {
                jsoncons::json semantic_wait = jsoncons::json::null();
                if (value.semantic_wait) {
                    semantic_wait = std::visit(
                        [](const auto& target) -> jsoncons::json {
                            using W = std::decay_t<decltype(target)>;
                            if constexpr (std::is_same_v<W, SceneConditionWaitTarget>)
                                return jsoncons::json::object({{"kind", "condition"}});
                            else if constexpr (std::is_same_v<W,
                                                              ScenePresentationOperationWaitTarget>)
                                return jsoncons::json::object({{"kind", "presentation-operation"},
                                                               {"event", target.event.text()}});
                            else if constexpr (std::is_same_v<W, SceneAudioOperationWaitTarget>)
                                return jsoncons::json::object(
                                    {{"kind", "audio-operation"}, {"event", target.event.text()}});
                            else if constexpr (std::is_same_v<W,
                                                              SceneCompositionSignalWaitTarget>) {
                                jsoncons::json selector;
                                if (const auto* instance =
                                        std::get_if<compiled::CompositionSignalInstanceTarget>(
                                            &target.target))
                                    selector = jsoncons::json::object(
                                        {{"kind", "instance"},
                                         {"slotId", instance->slot.text()},
                                         {"address",
                                          encode_durable_stage_address(instance->address)}});
                                else
                                    selector = jsoncons::json::object(
                                        {{"kind", "composition"},
                                         {"composition",
                                          std::get<CompositionId>(target.target).text()}});
                                return jsoncons::json::object(
                                    {{"kind", "composition-signal"},
                                     {"owner",
                                      target.owner == compiled::ScenePresentationOwner::Invocation
                                          ? "invocation"
                                          : "active-room"},
                                     {"target", std::move(selector)},
                                     {"signal", target.signal}});
                            } else {
                                const auto owner =
                                    target.owner == compiled::ScenePresentationOwner::Invocation
                                        ? "invocation"
                                    : target.owner == compiled::ScenePresentationOwner::ActiveRoom
                                        ? "active-room"
                                        : "runtime-session";
                                const auto slot = target.slot == compiled::LayoutSlot::Hud ? "hud"
                                                  : target.slot == compiled::LayoutSlot::DialogueBox
                                                      ? "dialogue-box"
                                                  : target.slot == compiled::LayoutSlot::Overlay
                                                      ? "overlay"
                                                      : "custom";
                                return jsoncons::json::object({{"kind", "layout-signal"},
                                                               {"owner", owner},
                                                               {"slot", slot},
                                                               {"occurrence", target.occurrence},
                                                               {"signal", target.signal.text()}});
                            }
                        },
                        *value.semantic_wait);
                }
                substate =
                    jsoncons::json::object({{"kind", "instruction-complete"},
                                            {"nextStep", encode_optional_id(value.next_step)},
                                            {"autosaveSafePoint", value.autosave_safe_point},
                                            {"semanticWait", std::move(semantic_wait)}});
            } else if constexpr (std::is_same_v<T, SceneAutosavePendingPosition>)
                substate =
                    jsoncons::json::object({{"kind", "autosave-pending"},
                                            {"completedStep", value.completed_step.text()},
                                            {"nextStep", encode_optional_id(value.next_step)}});
            else if constexpr (std::is_same_v<T, SceneChoiceSelectionPosition>)
                substate = jsoncons::json::object({{"kind", "choice-selection"}});
            else if constexpr (std::is_same_v<T, SceneActivityPreEntryPosition>)
                substate = jsoncons::json::object({{"kind", "activity-pre-entry"}});
            else
                substate =
                    jsoncons::json::object({{"kind", "choice-effects"},
                                            {"option", value.option.text()},
                                            {"nextEffect", value.next_effect},
                                            {"awaitingCompletion", value.awaiting_completion}});
        },
        position.substate);
    return jsoncons::json::object({{"nextStep", encode_optional_id(position.next_step)},
                                   {"stageInitialized", position.stage_initialized},
                                   {"substate", std::move(substate)}});
}

std::optional<SceneFramePosition> decode_scene_position(Decoder& d, const jsoncons::json& value,
                                                        std::string_view pointer)
{
    if (!d.object(value, pointer, {"nextStep", "stageInitialized", "substate"}))
        return std::nullopt;
    const auto* next = d.member(value, "nextStep", pointer);
    const auto* initialized = d.member(value, "stageInitialized", pointer);
    const auto* substate = d.member(value, "substate", pointer);
    auto next_id = next ? d.optional_id<SceneStepId>(*next, child(pointer, "nextStep"))
                        : Decoder::OptionalId<SceneStepId>{};
    auto stage_initialized =
        initialized ? d.boolean(*initialized, child(pointer, "stageInitialized")) : std::nullopt;
    if (!next_id || !stage_initialized || !substate || !substate->is_object()) {
        if (substate && !substate->is_object())
            d.error(k_type, "Expected a substate object.", child(pointer, "substate"));
        return std::nullopt;
    }
    const auto sub = child(pointer, "substate");
    const auto* kind = d.member(*substate, "kind", sub);
    auto name = kind ? d.string(*kind, child(sub, "kind")) : std::nullopt;
    if (!name)
        return std::nullopt;
    SceneStepSubstate decoded;
    if (*name == "ready") {
        d.object(*substate, sub, {"kind"});
        decoded = SceneStepReady{};
    } else if (*name == "instruction-complete") {
        d.object(*substate, sub, {"kind", "nextStep", "autosaveSafePoint", "semanticWait"});
        const auto* after = d.member(*substate, "nextStep", sub);
        const auto* autosave = d.member(*substate, "autosaveSafePoint", sub);
        const auto* semantic = d.member(*substate, "semanticWait", sub);
        auto after_id = after ? d.optional_id<SceneStepId>(*after, child(sub, "nextStep"))
                              : Decoder::OptionalId<SceneStepId>{};
        auto safe = autosave ? d.boolean(*autosave, child(sub, "autosaveSafePoint")) : std::nullopt;
        if (!after_id || !safe || semantic == nullptr)
            return std::nullopt;
        std::optional<SceneSemanticWaitTarget> semantic_wait;
        bool semantic_ok = semantic != nullptr;
        if (semantic && !semantic->is_null()) {
            const auto wait_pointer = child(sub, "semanticWait");
            const auto* wait_kind_value = d.member(*semantic, "kind", wait_pointer);
            auto wait_kind = wait_kind_value
                                 ? d.string(*wait_kind_value, child(wait_pointer, "kind"))
                                 : std::nullopt;
            semantic_ok = wait_kind.has_value();
            if (wait_kind && *wait_kind == "condition") {
                semantic_ok = d.object(*semantic, wait_pointer, {"kind"});
                if (semantic_ok)
                    semantic_wait = SceneConditionWaitTarget{};
            } else if (wait_kind && (*wait_kind == "presentation-operation" ||
                                     *wait_kind == "audio-operation")) {
                semantic_ok = d.object(*semantic, wait_pointer, {"kind", "event"});
                const auto* event = d.member(*semantic, "event", wait_pointer);
                auto event_id =
                    event ? d.id<SceneStepId>(*event, child(wait_pointer, "event")) : std::nullopt;
                semantic_ok = semantic_ok && event_id.has_value();
                if (semantic_ok)
                    semantic_wait =
                        *wait_kind == "presentation-operation"
                            ? SceneSemanticWaitTarget{ScenePresentationOperationWaitTarget{
                                  *event_id}}
                            : SceneSemanticWaitTarget{SceneAudioOperationWaitTarget{*event_id}};
            } else if (wait_kind && *wait_kind == "composition-signal") {
                semantic_ok =
                    d.object(*semantic, wait_pointer, {"kind", "owner", "target", "signal"});
                const auto* owner_value = d.member(*semantic, "owner", wait_pointer);
                const auto* target_value = d.member(*semantic, "target", wait_pointer);
                const auto* signal_value = d.member(*semantic, "signal", wait_pointer);
                auto owner = owner_value ? d.string(*owner_value, child(wait_pointer, "owner"))
                                         : std::nullopt;
                auto signal = signal_value ? d.string(*signal_value, child(wait_pointer, "signal"))
                                           : std::nullopt;
                const auto p = child(wait_pointer, "target");
                std::optional<compiled::CompositionSignalSelector> target;
                if (target_value && target_value->is_object()) {
                    const auto* kind = d.member(*target_value, "kind", p);
                    const auto target_kind =
                        kind ? json_access::get<std::string_view>(*kind) : std::nullopt;
                    if (target_kind && *target_kind == "composition" &&
                        d.object(*target_value, p, {"kind", "composition"})) {
                        if (const auto* value = d.member(*target_value, "composition", p))
                            if (auto id = d.id<CompositionId>(*value, child(p, "composition")))
                                target = *id;
                    } else if (target_kind && *target_kind == "instance" &&
                               d.object(*target_value, p, {"kind", "slotId", "address"})) {
                        const auto* slot_value = d.member(*target_value, "slotId", p);
                        const auto* address_value = d.member(*target_value, "address", p);
                        auto slot = slot_value
                                        ? d.id<StageMountSlotId>(*slot_value, child(p, "slotId"))
                                        : std::nullopt;
                        auto address = address_value ? decode_durable_stage_address(
                                                           d, *address_value, child(p, "address"))
                                                     : std::nullopt;
                        if (slot && address)
                            target = compiled::CompositionSignalInstanceTarget{*slot,
                                                                               std::move(*address)};
                    }
                }
                semantic_ok = semantic_ok && owner &&
                              (*owner == "invocation" || *owner == "active-room") && signal &&
                              !signal->empty() && target;
                if (semantic_ok)
                    semantic_wait = SceneCompositionSignalWaitTarget{
                        *owner == "invocation" ? compiled::ScenePresentationOwner::Invocation
                                               : compiled::ScenePresentationOwner::ActiveRoom,
                        std::move(*target), std::move(*signal)};
                else
                    d.error(k_value, "Invalid Composition Signal semantic wait.", wait_pointer);
            } else if (wait_kind && *wait_kind == "layout-signal") {
                semantic_ok = d.object(*semantic, wait_pointer,
                                       {"kind", "owner", "slot", "occurrence", "signal"});
                const auto* owner_value = d.member(*semantic, "owner", wait_pointer);
                const auto* slot_value = d.member(*semantic, "slot", wait_pointer);
                const auto* occurrence_value = d.member(*semantic, "occurrence", wait_pointer);
                const auto* signal_value = d.member(*semantic, "signal", wait_pointer);
                auto owner_name = owner_value ? d.string(*owner_value, child(wait_pointer, "owner"))
                                              : std::nullopt;
                auto slot_name =
                    slot_value ? d.string(*slot_value, child(wait_pointer, "slot")) : std::nullopt;
                auto occurrence =
                    occurrence_value
                        ? d.unsigned_integer<std::uint64_t>(*occurrence_value,
                                                            child(wait_pointer, "occurrence"), true)
                        : std::nullopt;
                auto signal_id = signal_value ? d.id<LayoutSignalId>(*signal_value,
                                                                     child(wait_pointer, "signal"))
                                              : std::nullopt;
                std::optional<compiled::ScenePresentationOwner> owner;
                if (owner_name && *owner_name == "invocation")
                    owner = compiled::ScenePresentationOwner::Invocation;
                else if (owner_name && *owner_name == "active-room")
                    owner = compiled::ScenePresentationOwner::ActiveRoom;
                else if (owner_name && *owner_name == "runtime-session")
                    owner = compiled::ScenePresentationOwner::RuntimeSession;
                std::optional<compiled::LayoutSlot> slot;
                if (slot_name && *slot_name == "hud")
                    slot = compiled::LayoutSlot::Hud;
                else if (slot_name && *slot_name == "dialogue-box")
                    slot = compiled::LayoutSlot::DialogueBox;
                else if (slot_name && *slot_name == "overlay")
                    slot = compiled::LayoutSlot::Overlay;
                else if (slot_name && *slot_name == "custom")
                    slot = compiled::LayoutSlot::Custom;
                semantic_ok =
                    semantic_ok && owner && slot && occurrence && *occurrence > 0 && signal_id;
                if (semantic_ok)
                    semantic_wait =
                        SceneLayoutSignalWaitTarget{*owner, *slot, *occurrence, *signal_id};
            } else if (wait_kind) {
                d.error(k_variant, "Unknown Scene semantic wait '" + *wait_kind + "'.",
                        child(wait_pointer, "kind"));
                semantic_ok = false;
            }
        }
        if (!semantic_ok)
            return std::nullopt;
        decoded = SceneInstructionCompletionPosition{std::move(after_id.value), *safe,
                                                     std::move(semantic_wait)};
    } else if (*name == "autosave-pending") {
        d.object(*substate, sub, {"kind", "completedStep", "nextStep"});
        const auto* completed = d.member(*substate, "completedStep", sub);
        const auto* after = d.member(*substate, "nextStep", sub);
        auto completed_id =
            completed ? d.id<SceneStepId>(*completed, child(sub, "completedStep")) : std::nullopt;
        auto after_id = after ? d.optional_id<SceneStepId>(*after, child(sub, "nextStep"))
                              : Decoder::OptionalId<SceneStepId>{};
        if (!completed_id || !after_id)
            return std::nullopt;
        decoded = SceneAutosavePendingPosition{std::move(*completed_id), std::move(after_id.value)};
    } else if (*name == "activity-pre-entry") {
        if (!d.object(*substate, sub, {"kind"}) || !next_id.value)
            return std::nullopt;
        decoded = SceneActivityPreEntryPosition{};
    } else if (*name == "choice-selection") {
        d.object(*substate, sub, {"kind"});
        decoded = SceneChoiceSelectionPosition{};
    } else if (*name == "choice-effects") {
        d.object(*substate, sub, {"kind", "option", "nextEffect", "awaitingCompletion"});
        const auto* option = d.member(*substate, "option", sub);
        const auto* effect = d.member(*substate, "nextEffect", sub);
        const auto* awaiting = d.member(*substate, "awaitingCompletion", sub);
        auto option_id =
            option ? d.id<SceneChoiceOptionId>(*option, child(sub, "option")) : std::nullopt;
        auto effect_index = effect
                                ? d.unsigned_integer<std::size_t>(*effect, child(sub, "nextEffect"))
                                : std::nullopt;
        auto awaiting_value =
            awaiting ? d.boolean(*awaiting, child(sub, "awaitingCompletion")) : std::nullopt;
        if (!option_id || !effect_index || !awaiting_value)
            return std::nullopt;
        decoded = SceneChoiceEffectPosition{std::move(*option_id), *effect_index, *awaiting_value};
    } else {
        d.error(k_variant, "Unknown Scene substate '" + *name + "'.", child(sub, "kind"));
        return std::nullopt;
    }
    return SceneFramePosition{std::move(next_id.value), std::move(decoded), *stage_initialized};
}

jsoncons::json encode_dialogue_position(const DialogueFramePosition& value)
{
    static constexpr std::string_view names[] = {
        "enter-block",     "present-segment",        "apply-segment-effects",
        "present-choices", "apply-choice-effects",   "follow-edge",
        "complete",        "apply-interrupt-effects"};
    return jsoncons::json::object({{"block", value.block.text()},
                                   {"segment", encode_optional_id(value.segment)},
                                   {"edge", encode_optional_id(value.edge)},
                                   {"stage", names[static_cast<std::size_t>(value.stage)]},
                                   {"nextEffect", value.next_effect},
                                   {"awaitingCompletion", value.awaiting_completion},
                                   {"nextCue", value.next_cue},
                                   {"revealProgress", value.reveal_progress},
                                   {"revealPage", value.reveal_page},
                                   {"effectCommand", encode_optional_id(value.effect_command)}});
}

std::optional<DialogueFramePosition>
decode_dialogue_position(Decoder& d, const jsoncons::json& value, std::string_view pointer)
{
    if (!d.object(value, pointer,
                  {"block", "segment", "edge", "stage", "nextEffect", "awaitingCompletion",
                   "nextCue", "revealProgress", "revealPage", "effectCommand"}))
        return std::nullopt;
    const auto* block = d.member(value, "block", pointer);
    const auto* segment = d.member(value, "segment", pointer);
    const auto* edge = d.member(value, "edge", pointer);
    const auto* stage = d.member(value, "stage", pointer);
    const auto* effect = d.member(value, "nextEffect", pointer);
    const auto* awaiting = d.member(value, "awaitingCompletion", pointer);
    const auto* next_cue = d.member(value, "nextCue", pointer);
    const auto* reveal_progress = d.member(value, "revealProgress", pointer);
    const auto* reveal_page = d.member(value, "revealPage", pointer);
    const auto* effect_command = d.member(value, "effectCommand", pointer);
    auto block_id = block ? d.id<DialogueBlockId>(*block, child(pointer, "block")) : std::nullopt;
    auto segment_id = segment
                          ? d.optional_id<DialogueSegmentId>(*segment, child(pointer, "segment"))
                          : Decoder::OptionalId<DialogueSegmentId>{};
    auto edge_id = edge ? d.optional_id<DialogueEdgeId>(*edge, child(pointer, "edge"))
                        : Decoder::OptionalId<DialogueEdgeId>{};
    auto name = stage ? d.string(*stage, child(pointer, "stage")) : std::nullopt;
    auto effect_index = effect
                            ? d.unsigned_integer<std::size_t>(*effect, child(pointer, "nextEffect"))
                            : std::nullopt;
    auto awaiting_value =
        awaiting ? d.boolean(*awaiting, child(pointer, "awaitingCompletion")) : std::nullopt;
    auto next_cue_index =
        next_cue ? d.unsigned_integer<std::size_t>(*next_cue, child(pointer, "nextCue"))
                 : std::nullopt;
    auto reveal_value = reveal_progress ? decode_finite_number(d, *reveal_progress,
                                                               child(pointer, "revealProgress"))
                                        : std::nullopt;
    auto effect_command_id = effect_command ? d.optional_id<InteractionInstructionId>(
                                                  *effect_command, child(pointer, "effectCommand"))
                                            : Decoder::OptionalId<InteractionInstructionId>{};
    auto page = reveal_page
                    ? d.unsigned_integer<std::size_t>(*reveal_page, child(pointer, "revealPage"))
                    : std::nullopt;
    if (!block_id || !segment_id || !edge_id || !name || !effect_index || !awaiting_value ||
        !next_cue_index || !reveal_value || !effect_command_id || !page)
        return std::nullopt;
    const std::array<std::string_view, 8> names = {
        "enter-block",     "present-segment",        "apply-segment-effects",
        "present-choices", "apply-choice-effects",   "follow-edge",
        "complete",        "apply-interrupt-effects"};
    const auto found = std::find(names.begin(), names.end(), *name);
    if (found == names.end()) {
        d.error(k_variant, "Unknown Dialogue stage '" + *name + "'.", child(pointer, "stage"));
        return std::nullopt;
    }
    return DialogueFramePosition{
        std::move(*block_id),
        std::move(segment_id.value),
        std::move(edge_id.value),
        static_cast<DialogueFramePosition::Stage>(std::distance(names.begin(), found)),
        *effect_index,
        *awaiting_value,
        *next_cue_index,
        *reveal_value,
        std::move(effect_command_id.value),
        *page};
}

jsoncons::json encode_interaction_program(const InteractionProgramRef& value)
{
    return std::visit(
        [](const auto& item) -> jsoncons::json {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, InteractionRuleProgramRef>)
                return jsoncons::json::object({{"kind", "rule"},
                                               {"interaction", item.interaction.text()},
                                               {"rule", item.rule.text()}});
            else if constexpr (std::is_same_v<T, VerbDefaultProgramRef>)
                return jsoncons::json::object(
                    {{"kind", "verb-default"}, {"verb", item.verb.text()}});
            else
                return jsoncons::json::object({{"kind", "project-undefined"}});
        },
        value);
}

std::optional<InteractionProgramRef>
decode_interaction_program(Decoder& d, const jsoncons::json& value, std::string_view pointer)
{
    if (!value.is_object()) {
        d.error(k_type, "Expected an interaction program object.", std::string(pointer));
        return std::nullopt;
    }
    const auto* kind = d.member(value, "kind", pointer);
    auto name = kind ? d.string(*kind, child(pointer, "kind")) : std::nullopt;
    if (!name)
        return std::nullopt;
    if (*name == "rule") {
        d.object(value, pointer, {"kind", "interaction", "rule"});
        const auto* interaction = d.member(value, "interaction", pointer);
        const auto* rule = d.member(value, "rule", pointer);
        auto interaction_id = interaction
                                  ? d.id<InteractionId>(*interaction, child(pointer, "interaction"))
                                  : std::nullopt;
        auto rule_id = rule ? d.id<InteractionRuleId>(*rule, child(pointer, "rule")) : std::nullopt;
        return interaction_id && rule_id
                   ? std::optional<InteractionProgramRef>(
                         InteractionRuleProgramRef{std::move(*interaction_id), std::move(*rule_id)})
                   : std::nullopt;
    }
    if (*name == "verb-default") {
        d.object(value, pointer, {"kind", "verb"});
        const auto* verb = d.member(value, "verb", pointer);
        auto verb_id = verb ? d.id<VerbId>(*verb, child(pointer, "verb")) : std::nullopt;
        return verb_id ? std::optional<InteractionProgramRef>(
                             VerbDefaultProgramRef{std::move(*verb_id)})
                       : std::nullopt;
    }
    if (*name == "project-undefined") {
        d.object(value, pointer, {"kind"});
        return InteractionProgramRef{ProjectUndefinedProgramRef{}};
    }
    d.error(k_variant, "Unknown interaction program kind '" + *name + "'.", child(pointer, "kind"));
    return std::nullopt;
}

jsoncons::json encode_interaction_position(const InteractionFramePosition& value)
{
    static constexpr std::string_view stages[] = {"selected-program", "verb-default",
                                                  "undefined-interaction", "complete"};
    static constexpr std::string_view outcomes[] = {"pending", "handled", "unhandled", "failed"};
    return jsoncons::json::object(
        {{"nextInstruction", encode_optional_id(value.next_instruction)},
         {"fallbackStage", stages[static_cast<std::size_t>(value.fallback_stage)]},
         {"outcome", outcomes[static_cast<std::size_t>(value.outcome)]},
         {"awaitingCompletion", value.awaiting_completion}});
}

std::optional<InteractionFramePosition>
decode_interaction_position(Decoder& d, const jsoncons::json& value, std::string_view pointer)
{
    if (!d.object(value, pointer,
                  {"nextInstruction", "fallbackStage", "outcome", "awaitingCompletion"}))
        return std::nullopt;
    const auto* next = d.member(value, "nextInstruction", pointer);
    const auto* stage = d.member(value, "fallbackStage", pointer);
    const auto* outcome = d.member(value, "outcome", pointer);
    const auto* awaiting = d.member(value, "awaitingCompletion", pointer);
    auto next_id =
        next ? d.optional_id<InteractionInstructionId>(*next, child(pointer, "nextInstruction"))
             : Decoder::OptionalId<InteractionInstructionId>{};
    auto stage_name = stage ? d.string(*stage, child(pointer, "fallbackStage")) : std::nullopt;
    auto outcome_name = outcome ? d.string(*outcome, child(pointer, "outcome")) : std::nullopt;
    auto awaiting_value =
        awaiting ? d.boolean(*awaiting, child(pointer, "awaitingCompletion")) : std::nullopt;
    if (!next_id || !stage_name || !outcome_name || !awaiting_value)
        return std::nullopt;
    const std::array<std::string_view, 4> stages = {"selected-program", "verb-default",
                                                    "undefined-interaction", "complete"};
    const std::array<std::string_view, 4> outcomes = {"pending", "handled", "unhandled", "failed"};
    const auto stage_found = std::find(stages.begin(), stages.end(), *stage_name);
    const auto outcome_found = std::find(outcomes.begin(), outcomes.end(), *outcome_name);
    if (stage_found == stages.end() || outcome_found == outcomes.end()) {
        d.error(k_variant, "Unknown interaction position value.", std::string(pointer));
        return std::nullopt;
    }
    return InteractionFramePosition{
        std::move(next_id.value),
        static_cast<InteractionFallbackStage>(std::distance(stages.begin(), stage_found)),
        static_cast<InteractionExecutionOutcome>(std::distance(outcomes.begin(), outcome_found)),
        *awaiting_value};
}

jsoncons::json encode_room_position(const RoomTransitionPosition& value)
{
    static constexpr std::string_view stages[] = {"source-can-leave",  "exit-condition",
                                                  "target-can-enter",  "before-leave",
                                                  "before-enter",      "commit-room-switch",
                                                  "after-leave",       "after-enter",
                                                  "rejection-program", "complete"};
    return jsoncons::json::object({{"stage", stages[static_cast<std::size_t>(value.stage)]},
                                   {"nextEffect", value.next_effect},
                                   {"awaitingCompletion", value.awaiting_completion}});
}

std::optional<RoomTransitionPosition> decode_room_position(Decoder& d, const jsoncons::json& value,
                                                           std::string_view pointer)
{
    if (!d.object(value, pointer, {"stage", "nextEffect", "awaitingCompletion"}))
        return std::nullopt;
    const auto* stage = d.member(value, "stage", pointer);
    const auto* effect = d.member(value, "nextEffect", pointer);
    const auto* awaiting = d.member(value, "awaitingCompletion", pointer);
    auto name = stage ? d.string(*stage, child(pointer, "stage")) : std::nullopt;
    auto effect_index = effect
                            ? d.unsigned_integer<std::size_t>(*effect, child(pointer, "nextEffect"))
                            : std::nullopt;
    auto awaiting_value =
        awaiting ? d.boolean(*awaiting, child(pointer, "awaitingCompletion")) : std::nullopt;
    if (!name || !effect_index || !awaiting_value)
        return std::nullopt;
    const std::array<std::string_view, 10> names = {"source-can-leave",  "exit-condition",
                                                    "target-can-enter",  "before-leave",
                                                    "before-enter",      "commit-room-switch",
                                                    "after-leave",       "after-enter",
                                                    "rejection-program", "complete"};
    const auto found = std::find(names.begin(), names.end(), *name);
    if (found == names.end()) {
        d.error(k_variant, "Unknown Room transition stage '" + *name + "'.",
                child(pointer, "stage"));
        return std::nullopt;
    }
    return RoomTransitionPosition{
        static_cast<RoomTransitionStage>(std::distance(names.begin(), found)), *effect_index,
        *awaiting_value};
}

jsoncons::json encode_dialogue_stage_state(const DialogueStageSlotRuntimeState& slot)
{
    if (!slot.value)
        return jsoncons::json::object(
            {{"slot", slot.slot.text()}, {"value", jsoncons::json::null()}});
    const auto& value = *slot.value;
    const std::array<std::string_view, 4> positions = {"left", "center", "right", "custom"};
    return jsoncons::json::object(
        {{"slot", slot.slot.text()},
         {"value", with_expression_weight(
                       jsoncons::json::object(
                           {{"character", value.character.text()},
                            {"profileId", value.profile_id.text()},
                            {"poseId", value.pose_id.text()},
                            {"expressionId", value.expression_id.text()},
                            {"appearanceId", encode_optional_id(value.appearance_id)},
                            {"position", positions[static_cast<std::size_t>(value.position)]},
                            {"offset", jsoncons::json::object(
                                           {{"x", value.offset.x}, {"y", value.offset.y}})},
                            {"scale", value.scale},
                            {"visible", value.visible}}),
                       value.expression_weight)}});
}

std::optional<DialogueStageSlotRuntimeState>
decode_dialogue_stage_state(Decoder& d, const jsoncons::json& value, std::string_view pointer)
{
    if (!d.object(value, pointer, {"slot", "value"}))
        return std::nullopt;
    const auto* slot_value = d.member(value, "slot", pointer);
    const auto* state_value = d.member(value, "value", pointer);
    auto slot =
        slot_value ? d.id<DialogueStageSlotId>(*slot_value, child(pointer, "slot")) : std::nullopt;
    if (!slot || state_value == nullptr)
        return std::nullopt;
    if (state_value->is_null())
        return DialogueStageSlotRuntimeState{std::move(*slot), std::nullopt};
    const auto state_pointer = child(pointer, "value");
    if (!d.object(*state_value, state_pointer,
                  {"character", "profileId", "poseId", "expressionId", "appearanceId", "position",
                   "offset", "scale", "visible", "weight"}))
        return std::nullopt;
    const auto* character_value = d.member(*state_value, "character", state_pointer);
    const auto* profile_value = d.member(*state_value, "profileId", state_pointer);
    const auto* pose_value = d.member(*state_value, "poseId", state_pointer);
    const auto* expression_value = d.member(*state_value, "expressionId", state_pointer);
    const auto* appearance_value = d.member(*state_value, "appearanceId", state_pointer);
    const auto* position_value = d.member(*state_value, "position", state_pointer);
    const auto* offset_value = d.member(*state_value, "offset", state_pointer);
    const auto* scale_value = d.member(*state_value, "scale", state_pointer);
    const auto* visible_value = d.member(*state_value, "visible", state_pointer);
    auto character = character_value
                         ? d.id<CharacterId>(*character_value, child(state_pointer, "character"))
                         : std::nullopt;
    auto profile = profile_value ? d.id<CharacterPresentationProfileId>(
                                       *profile_value, child(state_pointer, "profileId"))
                                 : std::nullopt;
    auto pose = pose_value ? d.id<CharacterPoseId>(*pose_value, child(state_pointer, "poseId"))
                           : std::nullopt;
    auto expression =
        expression_value
            ? d.id<CharacterExpressionId>(*expression_value, child(state_pointer, "expressionId"))
            : std::nullopt;
    auto appearance = appearance_value
                          ? d.optional_id<CharacterAppearanceId>(
                                *appearance_value, child(state_pointer, "appearanceId"))
                          : Decoder::OptionalId<CharacterAppearanceId>{};
    auto position_name =
        position_value ? d.string(*position_value, child(state_pointer, "position")) : std::nullopt;
    std::optional<compiled::ActorPosition> position;
    if (position_name) {
        if (*position_name == "left")
            position = compiled::ActorPosition::Left;
        else if (*position_name == "center")
            position = compiled::ActorPosition::Center;
        else if (*position_name == "right")
            position = compiled::ActorPosition::Right;
        else if (*position_name == "custom")
            position = compiled::ActorPosition::Custom;
        else
            d.error(k_variant, "Unknown Dialogue Stage position '" + *position_name + "'.",
                    child(state_pointer, "position"));
    }
    std::optional<compiled::Vector2> offset;
    if (offset_value && d.object(*offset_value, child(state_pointer, "offset"), {"x", "y"})) {
        const auto offset_pointer = child(state_pointer, "offset");
        const auto* x_value = d.member(*offset_value, "x", offset_pointer);
        const auto* y_value = d.member(*offset_value, "y", offset_pointer);
        auto x =
            x_value ? decode_finite_number(d, *x_value, child(offset_pointer, "x")) : std::nullopt;
        auto y =
            y_value ? decode_finite_number(d, *y_value, child(offset_pointer, "y")) : std::nullopt;
        if (x && y)
            offset = compiled::Vector2{*x, *y};
    }
    auto scale = scale_value ? decode_finite_number(d, *scale_value, child(state_pointer, "scale"))
                             : std::nullopt;
    auto visible =
        visible_value ? d.boolean(*visible_value, child(state_pointer, "visible")) : std::nullopt;
    const auto weight = decode_expression_weight(d, *state_value, state_pointer);
    if (!character || !profile || !pose || !expression || !appearance || !position || !offset ||
        !scale || *scale <= 0.0 || !visible || !weight)
        return std::nullopt;
    return DialogueStageSlotRuntimeState{
        std::move(*slot),
        compiled::DialogueStageSlotState{
            std::move(*character), std::move(*profile), std::move(*pose), std::move(*expression),
            std::move(appearance.value), *position, *offset, *scale, *visible, *weight}};
}

jsoncons::json encode_dialogue_media_content(const compiled::DialogueMediaContent& content)
{
    return std::visit(
        [](const auto& value) -> jsoncons::json {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, compiled::DialogueImageMedia>)
                return jsoncons::json::object({{"kind", "image"}, {"asset", value.asset.text()}});
            else
                return with_expression_weight(
                    jsoncons::json::object(
                        {{"kind", "character"},
                         {"character", value.character.text()},
                         {"profileId", value.profile_id.text()},
                         {"poseId", value.pose_id.text()},
                         {"expressionId", value.expression_id.text()},
                         {"appearanceId", encode_optional_id(value.appearance_id)}}),
                    value.expression_weight);
        },
        content);
}

std::optional<compiled::DialogueMediaContent>
decode_dialogue_media_content(Decoder& d, const jsoncons::json& value, std::string_view pointer)
{
    if (!value.is_object())
        return std::nullopt;
    const auto* kind_value = d.member(value, "kind", pointer);
    auto kind = kind_value ? d.string(*kind_value, child(pointer, "kind")) : std::nullopt;
    if (!kind)
        return std::nullopt;
    if (*kind == "image") {
        if (!d.object(value, pointer, {"kind", "asset"}))
            return std::nullopt;
        const auto* asset_value = d.member(value, "asset", pointer);
        auto asset =
            asset_value ? d.id<AssetId>(*asset_value, child(pointer, "asset")) : std::nullopt;
        return asset ? std::optional<compiled::DialogueMediaContent>(
                           compiled::DialogueImageMedia{std::move(*asset)})
                     : std::nullopt;
    }
    if (*kind == "character") {
        if (!d.object(value, pointer,
                      {"kind", "character", "profileId", "poseId", "expressionId", "appearanceId",
                       "weight"}))
            return std::nullopt;
        const auto* character_value = d.member(value, "character", pointer);
        const auto* profile_value = d.member(value, "profileId", pointer);
        const auto* pose_value = d.member(value, "poseId", pointer);
        const auto* expression_value = d.member(value, "expressionId", pointer);
        const auto* appearance_value = d.member(value, "appearanceId", pointer);
        auto character = character_value
                             ? d.id<CharacterId>(*character_value, child(pointer, "character"))
                             : std::nullopt;
        auto profile =
            profile_value
                ? d.id<CharacterPresentationProfileId>(*profile_value, child(pointer, "profileId"))
                : std::nullopt;
        auto pose = pose_value ? d.id<CharacterPoseId>(*pose_value, child(pointer, "poseId"))
                               : std::nullopt;
        auto expression =
            expression_value
                ? d.id<CharacterExpressionId>(*expression_value, child(pointer, "expressionId"))
                : std::nullopt;
        auto appearance = appearance_value ? d.optional_id<CharacterAppearanceId>(
                                                 *appearance_value, child(pointer, "appearanceId"))
                                           : Decoder::OptionalId<CharacterAppearanceId>{};
        const auto weight = decode_expression_weight(d, value, pointer);
        return character && profile && pose && expression && appearance && weight
                   ? std::optional<compiled::DialogueMediaContent>(compiled::DialogueCharacterMedia{
                         std::move(*character), std::move(*profile), std::move(*pose),
                         std::move(*expression), std::move(appearance.value), *weight})
                   : std::nullopt;
    }
    d.error(k_variant, "Unknown Dialogue media kind '" + *kind + "'.", child(pointer, "kind"));
    return std::nullopt;
}

jsoncons::json encode_dialogue_media_state(const DialogueMediaSlotRuntimeState& slot)
{
    return jsoncons::json::object(
        {{"slot", slot.slot.text()},
         {"content",
          slot.content ? encode_dialogue_media_content(*slot.content) : jsoncons::json::null()},
         {"visible", slot.visible}});
}

std::optional<DialogueMediaSlotRuntimeState>
decode_dialogue_media_state(Decoder& d, const jsoncons::json& value, std::string_view pointer)
{
    if (!d.object(value, pointer, {"slot", "content", "visible"}))
        return std::nullopt;
    const auto* slot_value = d.member(value, "slot", pointer);
    const auto* content_value = d.member(value, "content", pointer);
    const auto* visible_value = d.member(value, "visible", pointer);
    auto slot =
        slot_value ? d.id<DialogueMediaSlotId>(*slot_value, child(pointer, "slot")) : std::nullopt;
    auto visible =
        visible_value ? d.boolean(*visible_value, child(pointer, "visible")) : std::nullopt;
    std::optional<compiled::DialogueMediaContent> content;
    bool content_ok = content_value != nullptr;
    if (content_value && !content_value->is_null()) {
        content = decode_dialogue_media_content(d, *content_value, child(pointer, "content"));
        content_ok = content.has_value();
    }
    return slot && visible && content_ok
               ? std::optional<DialogueMediaSlotRuntimeState>(
                     DialogueMediaSlotRuntimeState{std::move(*slot), std::move(content), *visible})
               : std::nullopt;
}

jsoncons::json encode_command_result_value(const GameplayOperandValue& value)
{
    return std::visit(
        [](const auto& typed) -> jsoncons::json {
            using T = std::decay_t<decltype(typed)>;
            if constexpr (std::is_same_v<T, RoomId>)
                return jsoncons::json::object({{"kind", "room-instance"}, {"id", typed.text()}});
            else if constexpr (std::is_same_v<T, CharacterId>)
                return jsoncons::json::object({{"kind", "character"}, {"id", typed.text()}});
            else if constexpr (std::is_same_v<T, InteractableInstanceId>)
                return jsoncons::json::object({{"kind", "interactable"}, {"id", typed.text()}});
            else
                return jsoncons::json::object({{"kind", "invalid"}});
        },
        value);
}

std::optional<GameplayOperandValue>
decode_command_result_value(Decoder& d, const jsoncons::json& value, std::string_view pointer)
{
    if (!value.is_object()) {
        d.error(k_type, "Expected a Gameplay Command result value object.", std::string(pointer));
        return std::nullopt;
    }
    const auto* kind_value = d.member(value, "kind", pointer);
    auto kind = kind_value ? d.string(*kind_value, child(pointer, "kind")) : std::nullopt;
    if (!kind)
        return std::nullopt;
    if (*kind == "room-instance") {
        d.object(value, pointer, {"id", "kind"});
        const auto* id_value = d.member(value, "id", pointer);
        auto id = id_value ? d.id<RoomId>(*id_value, child(pointer, "id")) : std::nullopt;
        return id ? std::optional<GameplayOperandValue>(*id) : std::nullopt;
    }
    if (*kind == "character") {
        d.object(value, pointer, {"id", "kind"});
        const auto* id_value = d.member(value, "id", pointer);
        auto id = id_value ? d.id<CharacterId>(*id_value, child(pointer, "id")) : std::nullopt;
        return id ? std::optional<GameplayOperandValue>(*id) : std::nullopt;
    }
    if (*kind == "interactable") {
        d.object(value, pointer, {"id", "kind"});
        const auto* id_value = d.member(value, "id", pointer);
        auto id =
            id_value ? d.id<InteractableInstanceId>(*id_value, child(pointer, "id")) : std::nullopt;
        return id ? std::optional<GameplayOperandValue>(*id) : std::nullopt;
    }
    d.error(k_variant, "Unknown Gameplay Command result value kind '" + *kind + "'.",
            child(pointer, "kind"));
    return std::nullopt;
}

jsoncons::json encode_command_results(const std::vector<CommandResultBinding>& bindings)
{
    jsoncons::json result = jsoncons::json::array();
    for (const auto& binding : bindings)
        result.push_back(
            jsoncons::json::object({{"bindingId", binding.binding_id.text()},
                                    {"value", encode_command_result_value(binding.value)}}));
    return result;
}

std::optional<std::vector<CommandResultBinding>>
decode_command_results(Decoder& d, const jsoncons::json& value, std::string_view pointer)
{
    if (!value.is_array()) {
        d.error(k_type, "Expected an array.", std::string(pointer));
        return std::nullopt;
    }
    std::vector<CommandResultBinding> decoded_bindings;
    decoded_bindings.reserve(value.size());
    for (std::size_t item = 0; item < value.size(); ++item) {
        const auto item_pointer = index(pointer, item);
        const auto* binding = json_access::element(value, item);
        if (!binding || !d.object(*binding, item_pointer, {"bindingId", "value"}))
            return std::nullopt;
        const auto* id_value = d.member(*binding, "bindingId", item_pointer);
        const auto* result_value = d.member(*binding, "value", item_pointer);
        auto id = id_value
                      ? d.id<CommandResultBindingId>(*id_value, child(item_pointer, "bindingId"))
                      : std::nullopt;
        auto decoded = result_value ? decode_command_result_value(d, *result_value,
                                                                  child(item_pointer, "value"))
                                    : std::nullopt;
        if (!id || !decoded)
            return std::nullopt;
        decoded_bindings.push_back(CommandResultBinding{std::move(*id), std::move(*decoded)});
    }
    return decoded_bindings;
}

jsoncons::json
encode_interrupt_continuations(const std::vector<InterruptContinuation>& continuations)
{
    auto encoded = jsoncons::json::array();
    for (const auto& continuation : continuations)
        encoded.push_back(jsoncons::json::object(
            {{"block", continuation.block.text()}, {"segment", continuation.segment.text()}}));
    return encoded;
}

std::optional<std::vector<InterruptContinuation>>
decode_interrupt_continuations(Decoder& d, const jsoncons::json& value, std::string_view pointer)
{
    if (!value.is_array() || value.empty() || value.size() > max_interrupt_continuations) {
        d.error(k_type, "Expected one to eight Interrupt Continuations.", std::string(pointer));
        return std::nullopt;
    }
    std::vector<InterruptContinuation> decoded;
    decoded.reserve(value.size());
    for (std::size_t item = 0; item < value.size(); ++item) {
        const auto item_pointer = index(pointer, item);
        const auto* entry = json_access::element(value, item);
        if (!entry || !d.object(*entry, item_pointer, {"block", "segment"}))
            return std::nullopt;
        const auto* block_value = d.member(*entry, "block", item_pointer);
        const auto* segment_value = d.member(*entry, "segment", item_pointer);
        auto block = block_value ? d.id<DialogueBlockId>(*block_value, child(item_pointer, "block"))
                                 : std::nullopt;
        auto segment = segment_value
                           ? d.id<DialogueSegmentId>(*segment_value, child(item_pointer, "segment"))
                           : std::nullopt;
        if (!block || !segment)
            return std::nullopt;
        decoded.push_back({std::move(*block), std::move(*segment)});
    }
    return decoded;
}

jsoncons::json encode_active_interrupt(const ActiveDialogueInterrupt& active)
{
    auto payload = jsoncons::json::array();
    for (const auto& binding : active.payload) {
        auto entry = jsoncons::json::object({{"field", binding.field.text()}});
        if (const auto* instance = std::get_if<InteractableInstanceId>(&binding.value))
            entry.insert_or_assign("interactable", instance->text());
        else
            entry.insert_or_assign("value", encode_value(std::get<RuntimeValue>(binding.value)));
        payload.push_back(std::move(entry));
    }
    return jsoncons::json::object({{"interrupt", active.interrupt.text()},
                                   {"route", active.route.text()},
                                   {"payload", std::move(payload)}});
}

std::optional<ActiveDialogueInterrupt>
decode_active_interrupt(Decoder& d, const jsoncons::json& value, std::string_view pointer)
{
    if (!d.object(value, pointer, {"interrupt", "route", "payload"}))
        return std::nullopt;
    const auto* interrupt_value = d.member(value, "interrupt", pointer);
    const auto* route_value = d.member(value, "route", pointer);
    const auto* payload = d.member(value, "payload", pointer);
    auto interrupt = interrupt_value
                         ? d.id<DialogueInterruptId>(*interrupt_value, child(pointer, "interrupt"))
                         : std::nullopt;
    auto route = route_value ? d.id<DialogueInterruptRouteId>(*route_value, child(pointer, "route"))
                             : std::nullopt;
    const auto payload_pointer = child(pointer, "payload");
    if (payload && !payload->is_array())
        d.error(k_type, "Expected an array.", payload_pointer);
    if (!interrupt || !route || !payload || !payload->is_array())
        return std::nullopt;
    ActiveDialogueInterrupt decoded{std::move(*interrupt), std::move(*route), {}};
    for (std::size_t item = 0; item < payload->size(); ++item) {
        const auto item_pointer = index(payload_pointer, item);
        const auto* entry = json_access::element(*payload, item);
        if (!entry || !d.object(*entry, item_pointer, {"field", "value", "interactable"}))
            return std::nullopt;
        const auto* field_value = d.member(*entry, "field", item_pointer);
        auto field =
            field_value ? d.id<DialogueInterruptFieldId>(*field_value, child(item_pointer, "field"))
                        : std::nullopt;
        const auto* instance_value = json_access::member(*entry, "interactable");
        const auto* scalar_value =
            instance_value ? nullptr : d.member(*entry, "value", item_pointer);
        if (!field || (!instance_value && !scalar_value))
            return std::nullopt;
        if (instance_value) {
            auto instance =
                d.id<InteractableInstanceId>(*instance_value, child(item_pointer, "interactable"));
            if (!instance)
                return std::nullopt;
            decoded.payload.push_back({std::move(*field), std::move(*instance)});
        } else {
            auto scalar = decode_value(d, *scalar_value, child(item_pointer, "value"));
            if (!scalar)
                return std::nullopt;
            decoded.payload.push_back({std::move(*field), std::move(*scalar)});
        }
    }
    return decoded;
}

jsoncons::json encode_dialogue_window(const DialogueWindow& window)
{
    jsoncons::json entries = jsoncons::json::array();
    for (const auto& entry : window.entries) {
        entries.push_back(jsoncons::json::object({
            {"sequence", entry.sequence},
            {"kind", entry.kind == DialogueWindowEntryKind::Line ? "line" : "choice"},
            {"origin", jsoncons::json::object(
                           {{"recordId", entry.record_id.text()}, {"itemId", entry.item_id}})},
            {"seenTracking", entry.seen_tracking ? "normal" : "never"},
            {"seenKey", entry.seen_key ? jsoncons::json(*entry.seen_key) : jsoncons::json::null()},
            {"speaker", encode_optional_id(entry.speaker)},
            {"markup", entry.markup == TextMarkup::Plain ? "plain" : "active-text"},
            {"rawText", entry.raw_text},
            {"localizedMessage", encode_captured_message(entry.localized_message)},
            {"presentationMode", entry.presentation_mode},
            {"meta", encode_persistable_value(PersistableValue{entry.meta})},
        }));
    }
    return jsoncons::json::object(
        {{"nextSequence", window.next_sequence}, {"entries", std::move(entries)}});
}

std::optional<DialogueWindow> decode_dialogue_window(Decoder& d, const jsoncons::json& value,
                                                     std::string_view pointer)
{
    if (!d.object(value, pointer, {"nextSequence", "entries"}))
        return std::nullopt;
    const auto* next_value = d.member(value, "nextSequence", pointer);
    const auto* entries = d.member(value, "entries", pointer);
    const auto next =
        next_value
            ? d.unsigned_integer<std::uint64_t>(*next_value, child(pointer, "nextSequence"), true)
            : std::nullopt;
    if (!next || !entries || !entries->is_array()) {
        if (entries && !entries->is_array())
            d.error(k_type, "Expected a Dialogue Window entry array.", child(pointer, "entries"));
        return std::nullopt;
    }
    DialogueWindow window;
    window.next_sequence = *next;
    std::uint64_t last = 0;
    for (std::size_t i = 0; i < entries->size(); ++i) {
        const auto path = index(child(pointer, "entries"), i);
        const auto* item_ptr = json_access::element(*entries, i);
        if (!item_ptr)
            return std::nullopt;
        const auto& item = *item_ptr;
        if (!d.object(item, path,
                      {"sequence", "kind", "origin", "seenTracking", "seenKey", "speaker", "markup",
                       "rawText", "localizedMessage", "presentationMode", "meta"}))
            return std::nullopt;
        const auto* sequence_value = d.member(item, "sequence", path);
        auto sequence =
            sequence_value
                ? d.unsigned_integer<std::uint64_t>(*sequence_value, child(path, "sequence"), true)
                : std::nullopt;
        const auto* kind_value = d.member(item, "kind", path);
        auto kind = kind_value ? d.enumeration<DialogueWindowEntryKind>(
                                     *kind_value, child(path, "kind"),
                                     {{"line", DialogueWindowEntryKind::Line},
                                      {"choice", DialogueWindowEntryKind::Choice}})
                               : std::nullopt;
        const auto* origin = d.member(item, "origin", path);
        const auto origin_path = child(path, "origin");
        if (!origin || !d.object(*origin, origin_path, {"recordId", "itemId"}))
            return std::nullopt;
        const auto* record_value = d.member(*origin, "recordId", origin_path);
        const auto* item_value = d.member(*origin, "itemId", origin_path);
        auto record = record_value ? d.id<DialogueId>(*record_value, child(origin_path, "recordId"))
                                   : std::nullopt;
        auto item_id =
            item_value ? d.string(*item_value, child(origin_path, "itemId"), true) : std::nullopt;
        const auto* tracking_value = d.member(item, "seenTracking", path);
        auto tracking = tracking_value
                            ? d.enumeration<bool>(*tracking_value, child(path, "seenTracking"),
                                                  {{"normal", true}, {"never", false}})
                            : std::nullopt;
        const auto* key_value = d.member(item, "seenKey", path);
        auto key = key_value && !key_value->is_null()
                       ? d.string(*key_value, child(path, "seenKey"), true)
                       : std::nullopt;
        const auto* speaker_value = d.member(item, "speaker", path);
        auto speaker = speaker_value
                           ? d.optional_id<CharacterId>(*speaker_value, child(path, "speaker"))
                           : Decoder::OptionalId<CharacterId>{};
        const auto* markup_value = d.member(item, "markup", path);
        auto markup = markup_value
                          ? d.enumeration<TextMarkup>(*markup_value, child(path, "markup"),
                                                      {{"plain", TextMarkup::Plain},
                                                       {"active-text", TextMarkup::ActiveText}})
                          : std::nullopt;
        const auto* raw_value = d.member(item, "rawText", path);
        auto raw = raw_value ? d.string(*raw_value, child(path, "rawText")) : std::nullopt;
        const auto* captured_value = d.member(item, "localizedMessage", path);
        auto captured = captured_value ? decode_captured_message(d, *captured_value,
                                                                 child(path, "localizedMessage"))
                                       : std::nullopt;
        const auto* mode_value = d.member(item, "presentationMode", path);
        auto mode = mode_value ? d.string(*mode_value, child(path, "presentationMode"), true)
                               : std::nullopt;
        const auto* meta_value = d.member(item, "meta", path);
        auto meta = meta_value ? decode_persistable_value(d, *meta_value, child(path, "meta"))
                               : std::nullopt;
        if (!sequence || !kind || !record || !item_id || !tracking || !key_value ||
            (!key_value->is_null() && !key) || !speaker || !markup || !raw || !captured || !mode ||
            !meta || !std::holds_alternative<PersistableValue::Object>(meta->value) ||
            *sequence <= last || *sequence >= *next) {
            d.error(k_value, "Invalid Dialogue Window entry.", path);
            return std::nullopt;
        }
        last = *sequence;
        window.entries.push_back(DialogueWindowEntry{
            *sequence, *kind, std::move(*record), std::move(*item_id), *tracking, std::move(key),
            std::move(speaker.value), *markup, std::move(*raw), std::move(*captured),
            std::move(*mode), std::get<PersistableValue::Object>(std::move(meta->value))});
    }
    return window;
}

jsoncons::json encode_frame(const SavedFlowFrame& frame)
{
    return std::visit(
        [](const auto& value) -> jsoncons::json {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, SavedSceneFrame>) {
                jsoncons::json inputs = jsoncons::json::array();
                for (const auto& binding : value.inputs)
                    inputs.push_back(
                        jsoncons::json::object({{"inputId", binding.input_id.text()},
                                                {"value", encode_value(binding.value)}}));
                jsoncons::json handoff = jsoncons::json::null();
                if (value.dialogue_handoff) {
                    handoff = jsoncons::json::object(
                        {{"dialogueFrame", value.dialogue_handoff->dialogue_frame.value}});
                    if (value.dialogue_handoff->payload)
                        handoff.insert_or_assign("payload",
                                                 encode_value(*value.dialogue_handoff->payload));
                }
                return jsoncons::json::object(
                    {{"kind", "scene"},
                     {"id", value.snapshot_id.value},
                     {"scene", value.scene.text()},
                     {"position", encode_scene_position(value.position)},
                     {"destination", encode_destination(value.destination)},
                     {"inputs", std::move(inputs)},
                     {"lastChildOutcome", encode_optional_id(value.last_child_outcome)},
                     {"dialogueHandoff", std::move(handoff)},
                     {"preservedDialogueCaller",
                      value.preserved_dialogue_caller
                          ? jsoncons::json(value.preserved_dialogue_caller->value)
                          : jsoncons::json::null()}});
            } else if constexpr (std::is_same_v<T, SavedDialogueFrame>) {
                jsoncons::json stage_slots = jsoncons::json::array();
                for (const auto& slot : value.stage_slots)
                    stage_slots.push_back(encode_dialogue_stage_state(slot));
                jsoncons::json media_slots = jsoncons::json::array();
                for (const auto& slot : value.media_slots)
                    media_slots.push_back(encode_dialogue_media_state(slot));
                auto frame = jsoncons::json::object(
                    {{"kind", "dialogue"},
                     {"id", value.snapshot_id.value},
                     {"dialogue", value.dialogue.text()},
                     {"position", encode_dialogue_position(value.position)},
                     {"stageSlots", std::move(stage_slots)},
                     {"mediaSlots", std::move(media_slots)},
                     {"window", encode_dialogue_window(value.window)},
                     {"destination", encode_destination(value.destination)},
                     {"commandResults", encode_command_results(value.command_results)}});
                if (!value.interrupt_continuations.empty())
                    frame.insert_or_assign(
                        "interruptContinuations",
                        encode_interrupt_continuations(value.interrupt_continuations));
                if (value.active_interrupt)
                    frame.insert_or_assign("activeInterrupt",
                                           encode_active_interrupt(*value.active_interrupt));
                return frame;
            } else if constexpr (std::is_same_v<T, SavedInteractionFrame>) {
                jsoncons::json bindings = jsoncons::json::array();
                for (const auto& binding : value.invocation.bindings) {
                    auto subject_json = std::visit(
                        [](const auto& subject) -> jsoncons::json {
                            using S = std::decay_t<decltype(subject)>;
                            if constexpr (std::is_same_v<S, compiled::CharacterInteractionSubject>)
                                return jsoncons::json::object(
                                    {{"kind", "character"}, {"id", subject.character.text()}});
                            else if constexpr (std::is_same_v<
                                                   S, compiled::InteractableInteractionSubject>)
                                return jsoncons::json::object(
                                    {{"kind", "interactable"},
                                     {"id", subject.interactable.text()}});
                            else
                                return std::visit(
                                    [](const auto& reference) -> jsoncons::json {
                                        using F = std::decay_t<decltype(reference)>;
                                        if constexpr (std::is_same_v<F, RoomFeatureRef>)
                                            return jsoncons::json::object(
                                                {{"kind", "feature"},
                                                 {"ownerKind", "room"},
                                                 {"ownerId", reference.room.text()},
                                                 {"featureId", reference.feature_id.text()}});
                                        else
                                            return jsoncons::json::object(
                                                {{"kind", "feature"},
                                                 {"ownerKind", "interactable"},
                                                 {"ownerId", reference.interactable.text()},
                                                 {"featureId", reference.feature_id.text()}});
                                    },
                                    subject.feature);
                        },
                        binding.subject);
                    bindings.push_back(
                        jsoncons::json::object({{"slotId", binding.slot_id.text()},
                                                {"subject", std::move(subject_json)}}));
                }
                return jsoncons::json::object(
                    {{"kind", "interaction"},
                     {"id", value.snapshot_id.value},
                     {"invocation",
                      jsoncons::json::object({{"verb", value.invocation.verb.text()},
                                              {"room", encode_optional_id(value.invocation.room)},
                                              {"bindings", std::move(bindings)}})},
                     {"program", encode_interaction_program(value.program)},
                     {"position", encode_interaction_position(value.position)},
                     {"destination", encode_destination(value.destination)},
                     {"commandResults", encode_command_results(value.command_results)}});
            } else
                return jsoncons::json::object(
                    {{"kind", "room-transition"},
                     {"id", value.snapshot_id.value},
                     {"sourceRoom", encode_optional_id(value.source_room)},
                     {"targetRoom", value.target_room.text()},
                     {"selectedExit",
                      value.selected_exit
                          ? jsoncons::json::object({{"room", value.selected_exit->room.text()},
                                                    {"exit", value.selected_exit->exit_id.text()}})
                          : jsoncons::json::null()},
                     {"transitionKind", value.kind == RoomTransitionKind::NavigationAttempt
                                            ? "navigation-attempt"
                                            : "directed-room-change"},
                     {"entryCause", room_entry_cause_name(value.entry_cause)},
                     {"sourceContext", encode_room_context(value.source_context)},
                     {"position", encode_room_position(value.position)},
                     {"destination", encode_destination(value.destination)},
                     {"rejectionStage",
                      value.rejection_stage
                          ? jsoncons::json(
                                value.rejection_stage == RoomRejectionStage::SourceCanLeave
                                    ? "source-can-leave"
                                : value.rejection_stage == RoomRejectionStage::ExitEligibility
                                    ? "exit-eligibility"
                                    : "target-can-enter")
                          : jsoncons::json::null()},
                     {"commandResults", encode_command_results(value.command_results)}});
        },
        frame);
}

std::optional<SavedFlowFrame> decode_frame(Decoder& d, const jsoncons::json& value,
                                           std::string_view pointer)
{
    if (!value.is_object()) {
        d.error(k_type, "Expected a flow frame object.", std::string(pointer));
        return std::nullopt;
    }
    const auto* kind = d.member(value, "kind", pointer);
    const auto* id = d.member(value, "id", pointer);
    auto name = kind ? d.string(*kind, child(pointer, "kind")) : std::nullopt;
    auto snapshot =
        id ? d.unsigned_integer<std::uint64_t>(*id, child(pointer, "id"), true) : std::nullopt;
    if (!name || !snapshot)
        return std::nullopt;
    if (*name == "scene") {
        d.object(value, pointer,
                 {"kind", "id", "scene", "position", "destination", "inputs", "lastChildOutcome",
                  "dialogueHandoff", "preservedDialogueCaller"});
        const auto* scene = d.member(value, "scene", pointer);
        const auto* position = d.member(value, "position", pointer);
        const auto* destination = d.member(value, "destination", pointer);
        const auto* inputs = d.member(value, "inputs", pointer);
        const auto* outcome = d.member(value, "lastChildOutcome", pointer);
        const auto* handoff = d.member(value, "dialogueHandoff", pointer);
        const auto* preserved = d.member(value, "preservedDialogueCaller", pointer);
        auto scene_id = scene ? d.id<SceneId>(*scene, child(pointer, "scene")) : std::nullopt;
        auto saved_position = position
                                  ? decode_scene_position(d, *position, child(pointer, "position"))
                                  : std::nullopt;
        auto saved_destination =
            destination ? decode_destination(d, *destination, child(pointer, "destination"))
                        : std::nullopt;
        std::vector<compiled::SceneInputBinding> decoded_inputs;
        if (!inputs || !inputs->is_array()) {
            if (inputs)
                d.error(k_type, "Expected an array.", child(pointer, "inputs"));
            return std::nullopt;
        }
        for (std::size_t item = 0; item < inputs->size(); ++item) {
            const auto* binding = json_access::element(*inputs, item);
            const auto binding_path = index(child(pointer, "inputs"), item);
            if (!binding || !d.object(*binding, binding_path, {"inputId", "value"}))
                return std::nullopt;
            const auto* input = d.member(*binding, "inputId", binding_path);
            const auto* runtime_value = d.member(*binding, "value", binding_path);
            auto input_id =
                input ? d.id<SceneInputId>(*input, child(binding_path, "inputId")) : std::nullopt;
            auto decoded_value = runtime_value
                                     ? decode_value(d, *runtime_value, child(binding_path, "value"))
                                     : std::nullopt;
            if (!input_id || !decoded_value)
                return std::nullopt;
            decoded_inputs.push_back(
                compiled::SceneInputBinding{std::move(*input_id), std::move(*decoded_value)});
        }
        auto last_child_outcome =
            outcome ? d.optional_id<SceneOutcomeId>(*outcome, child(pointer, "lastChildOutcome"))
                    : Decoder::OptionalId<SceneOutcomeId>{};
        std::optional<SavedDialogueHandoffState> decoded_handoff;
        bool handoff_ok = handoff != nullptr;
        if (handoff && !handoff->is_null()) {
            const auto handoff_path = child(pointer, "dialogueHandoff");
            if (!d.object(*handoff, handoff_path, {"dialogueFrame", "payload"}))
                return std::nullopt;
            const auto* dialogue_frame = d.member(*handoff, "dialogueFrame", handoff_path);
            auto frame = dialogue_frame
                             ? d.unsigned_integer<std::uint64_t>(
                                   *dialogue_frame, child(handoff_path, "dialogueFrame"), true)
                             : std::nullopt;
            std::optional<RuntimeValue> payload;
            bool payload_ok = true;
            if (const auto* payload_value = json_access::member(*handoff, "payload")) {
                payload = decode_value(d, *payload_value, child(handoff_path, "payload"));
                payload_ok = payload.has_value();
            }
            if (frame && payload_ok)
                decoded_handoff = SavedDialogueHandoffState{{*frame}, std::move(payload)};
            else
                handoff_ok = false;
        }
        std::optional<SavedFlowFrameId> preserved_frame;
        bool preserved_ok = preserved != nullptr;
        if (preserved && !preserved->is_null()) {
            auto frame = d.unsigned_integer<std::uint64_t>(
                *preserved, child(pointer, "preservedDialogueCaller"), true);
            if (frame)
                preserved_frame = SavedFlowFrameId{*frame};
            else
                preserved_ok = false;
        }
        return scene_id && saved_position && saved_destination && last_child_outcome.valid &&
                       handoff_ok && preserved_ok
                   ? std::optional<SavedFlowFrame>(
                         SavedSceneFrame{{*snapshot},
                                         std::move(*scene_id),
                                         std::move(*saved_position),
                                         std::move(*saved_destination),
                                         std::move(decoded_inputs),
                                         std::move(last_child_outcome.value),
                                         std::move(decoded_handoff),
                                         preserved_frame})
                   : std::nullopt;
    }
    if (*name == "dialogue") {
        d.object(value, pointer,
                 {"kind", "id", "dialogue", "position", "stageSlots", "mediaSlots", "destination",
                  "commandResults", "window", "interruptContinuations", "activeInterrupt"});
        const auto* dialogue = d.member(value, "dialogue", pointer);
        const auto* position = d.member(value, "position", pointer);
        const auto* stage_slots = d.member(value, "stageSlots", pointer);
        const auto* media_slots = d.member(value, "mediaSlots", pointer);
        const auto* window_value = d.member(value, "window", pointer);
        auto window = window_value
                          ? decode_dialogue_window(d, *window_value, child(pointer, "window"))
                          : std::nullopt;
        const auto* destination = d.member(value, "destination", pointer);
        const auto* command_results = d.member(value, "commandResults", pointer);
        auto dialogue_id =
            dialogue ? d.id<DialogueId>(*dialogue, child(pointer, "dialogue")) : std::nullopt;
        auto saved_position =
            position ? decode_dialogue_position(d, *position, child(pointer, "position"))
                     : std::nullopt;
        auto saved_destination =
            destination ? decode_destination(d, *destination, child(pointer, "destination"))
                        : std::nullopt;
        auto decoded_command_results =
            command_results
                ? decode_command_results(d, *command_results, child(pointer, "commandResults"))
                : std::nullopt;
        std::vector<DialogueStageSlotRuntimeState> decoded_stage_slots;
        if (!stage_slots || !stage_slots->is_array()) {
            if (stage_slots)
                d.error(k_type, "Expected an array.", child(pointer, "stageSlots"));
            return std::nullopt;
        }
        for (std::size_t item = 0; item < stage_slots->size(); ++item) {
            const auto* slot = json_access::element(*stage_slots, item);
            auto decoded = slot ? decode_dialogue_stage_state(
                                      d, *slot, index(child(pointer, "stageSlots"), item))
                                : std::nullopt;
            if (!decoded)
                return std::nullopt;
            decoded_stage_slots.push_back(std::move(*decoded));
        }
        std::vector<DialogueMediaSlotRuntimeState> decoded_media_slots;
        if (!media_slots || !media_slots->is_array()) {
            if (media_slots)
                d.error(k_type, "Expected an array.", child(pointer, "mediaSlots"));
            return std::nullopt;
        }
        for (std::size_t item = 0; item < media_slots->size(); ++item) {
            const auto* slot = json_access::element(*media_slots, item);
            auto decoded = slot ? decode_dialogue_media_state(
                                      d, *slot, index(child(pointer, "mediaSlots"), item))
                                : std::nullopt;
            if (!decoded)
                return std::nullopt;
            decoded_media_slots.push_back(std::move(*decoded));
        }
        std::vector<InterruptContinuation> continuations;
        if (const auto* encoded = json_access::member(value, "interruptContinuations")) {
            auto decoded = decode_interrupt_continuations(d, *encoded,
                                                          child(pointer, "interruptContinuations"));
            if (!decoded)
                return std::nullopt;
            continuations = std::move(*decoded);
        }
        std::optional<ActiveDialogueInterrupt> active_interrupt;
        if (const auto* encoded = json_access::member(value, "activeInterrupt")) {
            active_interrupt =
                decode_active_interrupt(d, *encoded, child(pointer, "activeInterrupt"));
            if (!active_interrupt)
                return std::nullopt;
        }
        return dialogue_id && saved_position && saved_destination && decoded_command_results &&
                       window
                   ? std::optional<SavedFlowFrame>(
                         SavedDialogueFrame{{*snapshot},
                                            std::move(*dialogue_id),
                                            std::move(*saved_position),
                                            std::move(decoded_stage_slots),
                                            std::move(decoded_media_slots),
                                            std::move(*saved_destination),
                                            std::move(*decoded_command_results),
                                            std::move(*window),
                                            std::move(continuations),
                                            std::move(active_interrupt)})
                   : std::nullopt;
    }
    if (*name == "interaction") {
        d.object(
            value, pointer,
            {"kind", "id", "invocation", "program", "position", "destination", "commandResults"});
        const auto* invocation = d.member(value, "invocation", pointer);
        const auto* program = d.member(value, "program", pointer);
        const auto* position = d.member(value, "position", pointer);
        const auto* destination = d.member(value, "destination", pointer);
        const auto* command_results = d.member(value, "commandResults", pointer);
        if (!invocation ||
            !d.object(*invocation, child(pointer, "invocation"), {"verb", "room", "bindings"}))
            return std::nullopt;
        const auto invoke = child(pointer, "invocation");
        const auto* verb = d.member(*invocation, "verb", invoke);
        const auto* room = d.member(*invocation, "room", invoke);
        const auto* bindings = d.member(*invocation, "bindings", invoke);
        auto verb_id = verb ? d.id<VerbId>(*verb, child(invoke, "verb")) : std::nullopt;
        auto room_id = room ? d.optional_id<RoomId>(*room, child(invoke, "room"))
                            : Decoder::OptionalId<RoomId>{};
        std::vector<InteractionSubjectBinding> decoded_bindings;
        if (!bindings || !bindings->is_array()) {
            if (bindings)
                d.error(k_type, "Expected an array.", child(invoke, "bindings"));
            return std::nullopt;
        }
        for (std::size_t item = 0; item < bindings->size(); ++item) {
            const auto* binding = json_access::element(*bindings, item);
            const auto binding_path = index(child(invoke, "bindings"), item);
            if (!binding || !d.object(*binding, binding_path, {"slotId", "subject"}))
                continue;
            const auto* slot = d.member(*binding, "slotId", binding_path);
            const auto* source = d.member(*binding, "subject", binding_path);
            auto slot_id =
                slot ? d.id<VerbSlotId>(*slot, child(binding_path, "slotId")) : std::nullopt;
            const auto subject_path = child(binding_path, "subject");
            if (!source || !source->is_object()) {
                if (source)
                    d.error(k_type, "Expected an Interaction subject object.", subject_path);
                continue;
            }
            std::optional<compiled::InteractionSubject> decoded_subject;
            const auto* kind = d.member(*source, "kind", subject_path);
            const auto name = kind ? d.string(*kind, child(subject_path, "kind")) : std::nullopt;
            if (name && *name == "character") {
                d.object(*source, subject_path, {"kind", "id"});
                const auto* id = d.member(*source, "id", subject_path);
                auto subject_id =
                    id ? d.id<CharacterId>(*id, child(subject_path, "id")) : std::nullopt;
                if (subject_id)
                    decoded_subject = compiled::CharacterInteractionSubject{std::move(*subject_id)};
            } else if (name && *name == "interactable") {
                d.object(*source, subject_path, {"kind", "id"});
                const auto* id = d.member(*source, "id", subject_path);
                auto subject_id = id ? d.id<InteractableInstanceId>(*id, child(subject_path, "id"))
                                     : std::nullopt;
                if (subject_id)
                    decoded_subject =
                        compiled::InteractableInteractionSubject{std::move(*subject_id)};
            } else if (name && *name == "feature") {
                d.object(*source, subject_path, {"kind", "ownerKind", "ownerId", "featureId"});
                const auto* owner_kind = d.member(*source, "ownerKind", subject_path);
                const auto* owner_id = d.member(*source, "ownerId", subject_path);
                const auto* feature_id = d.member(*source, "featureId", subject_path);
                auto owner_name = owner_kind
                                      ? d.string(*owner_kind, child(subject_path, "ownerKind"))
                                      : std::nullopt;
                auto parsed_feature =
                    feature_id ? d.id<FeatureId>(*feature_id, child(subject_path, "featureId"))
                               : std::nullopt;
                if (owner_name && *owner_name == "room") {
                    auto parsed_owner =
                        owner_id ? d.id<RoomId>(*owner_id, child(subject_path, "ownerId"))
                                 : std::nullopt;
                    if (parsed_owner && parsed_feature)
                        decoded_subject = compiled::FeatureInteractionSubject{
                            RoomFeatureRef{std::move(*parsed_owner), std::move(*parsed_feature)}};
                } else if (owner_name && *owner_name == "interactable") {
                    auto parsed_owner = owner_id ? d.id<InteractableInstanceId>(
                                                       *owner_id, child(subject_path, "ownerId"))
                                                 : std::nullopt;
                    if (parsed_owner && parsed_feature)
                        decoded_subject =
                            compiled::FeatureInteractionSubject{InteractableFeatureRef{
                                std::move(*parsed_owner), std::move(*parsed_feature)}};
                } else if (owner_name) {
                    d.error(k_variant, "Unknown Feature owner kind '" + *owner_name + "'.",
                            child(subject_path, "ownerKind"));
                }
            } else if (name) {
                d.error(k_variant, "Unknown Interaction subject kind '" + *name + "'.",
                        child(subject_path, "kind"));
            }
            if (slot_id && decoded_subject)
                decoded_bindings.push_back({std::move(*slot_id), std::move(*decoded_subject)});
        }
        auto saved_program =
            program ? decode_interaction_program(d, *program, child(pointer, "program"))
                    : std::nullopt;
        auto saved_position =
            position ? decode_interaction_position(d, *position, child(pointer, "position"))
                     : std::nullopt;
        auto saved_destination =
            destination ? decode_destination(d, *destination, child(pointer, "destination"))
                        : std::nullopt;
        auto decoded_command_results =
            command_results
                ? decode_command_results(d, *command_results, child(pointer, "commandResults"))
                : std::nullopt;
        return verb_id && room_id && saved_program && saved_position && saved_destination &&
                       decoded_command_results
                   ? std::optional<SavedFlowFrame>(
                         SavedInteractionFrame{{*snapshot},
                                               {std::move(*verb_id), std::move(room_id.value),
                                                std::move(decoded_bindings)},
                                               std::move(*saved_program),
                                               std::move(*saved_position),
                                               std::move(*saved_destination),
                                               std::move(*decoded_command_results)})
                   : std::nullopt;
    }
    if (*name == "room-transition") {
        d.object(value, pointer,
                 {"kind", "id", "sourceRoom", "targetRoom", "selectedExit", "transitionKind",
                  "entryCause", "sourceContext", "position", "destination", "rejectionStage",
                  "commandResults"});
        const auto* source = d.member(value, "sourceRoom", pointer);
        const auto* target = d.member(value, "targetRoom", pointer);
        const auto* selected = d.member(value, "selectedExit", pointer);
        const auto* transition_kind = d.member(value, "transitionKind", pointer);
        const auto* entry_cause = d.member(value, "entryCause", pointer);
        const auto* source_context = d.member(value, "sourceContext", pointer);
        const auto* position = d.member(value, "position", pointer);
        const auto* destination = d.member(value, "destination", pointer);
        const auto* rejection_stage = d.member(value, "rejectionStage", pointer);
        const auto* command_results = d.member(value, "commandResults", pointer);
        auto source_id = source ? d.optional_id<RoomId>(*source, child(pointer, "sourceRoom"))
                                : Decoder::OptionalId<RoomId>{};
        auto target_id =
            target ? d.id<RoomId>(*target, child(pointer, "targetRoom")) : std::nullopt;
        std::optional<compiled::RoomExitRef> exit;
        if (selected && !selected->is_null()) {
            const auto selected_pointer = child(pointer, "selectedExit");
            if (d.object(*selected, selected_pointer, {"room", "exit"})) {
                const auto* room = d.member(*selected, "room", selected_pointer);
                const auto* exit_id = d.member(*selected, "exit", selected_pointer);
                auto room_id =
                    room ? d.id<RoomId>(*room, child(selected_pointer, "room")) : std::nullopt;
                auto parsed_exit = exit_id
                                       ? d.id<RoomExitId>(*exit_id, child(selected_pointer, "exit"))
                                       : std::nullopt;
                if (room_id && parsed_exit)
                    exit = compiled::RoomExitRef{std::move(*room_id), std::move(*parsed_exit)};
            }
        }
        auto parsed_kind =
            transition_kind
                ? decode_room_transition_kind(d, *transition_kind, child(pointer, "transitionKind"))
                : std::nullopt;
        auto parsed_cause =
            entry_cause ? decode_room_entry_cause(d, *entry_cause, child(pointer, "entryCause"))
                        : std::nullopt;
        auto parsed_source_context =
            source_context
                ? decode_room_context(d, *source_context, child(pointer, "sourceContext"))
                : std::nullopt;
        auto saved_position = position
                                  ? decode_room_position(d, *position, child(pointer, "position"))
                                  : std::nullopt;
        auto saved_destination =
            destination ? decode_destination(d, *destination, child(pointer, "destination"))
                        : std::nullopt;
        std::optional<RoomRejectionStage> parsed_rejection_stage;
        bool rejection_stage_ok = rejection_stage != nullptr;
        if (rejection_stage && !rejection_stage->is_null()) {
            auto parsed = d.string(*rejection_stage, child(pointer, "rejectionStage"));
            if (parsed) {
                if (*parsed == "source-can-leave")
                    parsed_rejection_stage = RoomRejectionStage::SourceCanLeave;
                else if (*parsed == "exit-eligibility")
                    parsed_rejection_stage = RoomRejectionStage::ExitEligibility;
                else if (*parsed == "target-can-enter")
                    parsed_rejection_stage = RoomRejectionStage::TargetCanEnter;
                else {
                    d.error(k_variant, "Unknown Room rejection stage '" + *parsed + "'.",
                            child(pointer, "rejectionStage"));
                    rejection_stage_ok = false;
                }
            } else
                rejection_stage_ok = false;
        }
        auto decoded_command_results =
            command_results
                ? decode_command_results(d, *command_results, child(pointer, "commandResults"))
                : std::nullopt;
        return source_id && target_id && parsed_kind && parsed_cause && parsed_source_context &&
                       saved_position && saved_destination && rejection_stage_ok &&
                       decoded_command_results &&
                       (selected == nullptr || selected->is_null() || exit)
                   ? std::optional<SavedFlowFrame>(
                         SavedRoomTransitionFrame{{*snapshot},
                                                  std::move(source_id.value),
                                                  std::move(*target_id),
                                                  std::move(exit),
                                                  *parsed_kind,
                                                  *parsed_cause,
                                                  std::move(*parsed_source_context),
                                                  std::move(*saved_position),
                                                  std::move(*saved_destination),
                                                  std::move(parsed_rejection_stage),
                                                  std::move(*decoded_command_results)})
                   : std::nullopt;
    }
    d.error(k_variant, "Unknown flow frame kind '" + *name + "'.", child(pointer, "kind"));
    return std::nullopt;
}

jsoncons::json encode_blocker(const std::optional<SavedFlowBlocker>& blocker)
{
    if (!blocker)
        return jsoncons::json::null();
    return std::visit(
        [](const auto& value) -> jsoncons::json {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, SavedInputBlocker>)
                return jsoncons::json::object({{"kind", "input"}, {"owner", value.owner.value}});
            else
                return jsoncons::json::object(
                    {{"kind", "duration"},
                     {"owner", value.owner.value},
                     {"remainingMs", static_cast<std::int64_t>(value.remaining.count())}});
        },
        *blocker);
}

std::optional<std::optional<SavedFlowBlocker>>
decode_blocker(Decoder& d, const jsoncons::json& value, std::string_view pointer)
{
    if (value.is_null())
        return std::optional<SavedFlowBlocker>{};
    if (!value.is_object()) {
        d.error(k_type, "Expected a blocker object or null.", std::string(pointer));
        return std::nullopt;
    }
    const auto* kind = d.member(value, "kind", pointer);
    const auto* owner = d.member(value, "owner", pointer);
    auto name = kind ? d.string(*kind, child(pointer, "kind")) : std::nullopt;
    auto owner_id = owner ? d.unsigned_integer<std::uint64_t>(*owner, child(pointer, "owner"), true)
                          : std::nullopt;
    if (!name || !owner_id)
        return std::nullopt;
    if (*name == "input") {
        d.object(value, pointer, {"kind", "owner"});
        return std::optional<SavedFlowBlocker>(SavedInputBlocker{{*owner_id}});
    }
    if (*name == "duration") {
        d.object(value, pointer, {"kind", "owner", "remainingMs"});
        const auto* remaining = d.member(value, "remainingMs", pointer);
        auto duration =
            remaining
                ? d.unsigned_integer<std::uint64_t>(*remaining, child(pointer, "remainingMs"), true)
                : std::nullopt;
        if (!duration ||
            *duration > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
            if (duration)
                d.error(k_value, "Duration is outside the supported range.",
                        child(pointer, "remainingMs"));
            return std::nullopt;
        }
        return std::optional<SavedFlowBlocker>(
            SavedDurationBlocker{{*owner_id}, std::chrono::milliseconds(*duration)});
    }
    if (*name == "stage-activity") {
        d.error(k_variant, "An active Stage Activity cannot appear in a saved Flow.",
                child(pointer, "kind"));
        return std::nullopt;
    }
    d.error(k_variant, "Unknown blocker kind '" + *name + "'.", child(pointer, "kind"));
    return std::nullopt;
}
} // namespace noveltea::core::save_state_codec
