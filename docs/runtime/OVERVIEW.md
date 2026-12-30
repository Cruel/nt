# Runtime Session, Flow and Saving

## Owns / does not own

Owns one running game: gameplay state, Room/Scene/Dialogue/Interaction execution, input dispatch,
capabilities, saves, rollback, player profiles and Flow prediction. CMake target:
`noveltea_runtime`.

Does not own:

- **Lua VM and bindings:** [Lua scripting](LUA_RUNTIME.md).
- **State and save types, codecs, compiled project:** files under `engine/src/core/`; see the
  [domain model](../architecture/CORE_DOMAIN_MODEL.md). Runtime changes often edit them.
- **Drawing, Stages and presentation coordination:** [rendering](../rendering/OVERVIEW.md).
- **Assets and audio playback:** [assets](../assets/OVERVIEW.md).
- **Frame loop and candidate replacement:** `GameHost` in `engine/src/host/game_host.cpp`; see
  [architecture](../architecture/OVERVIEW.md).
- **Menus, documents and input widgets:** [runtime UI](../ui/OVERVIEW.md).

## How it works

`RunningGame` joins an immutable `CompiledProject` to one `RuntimeSession`. The session owns
`SessionState`, the only mutable gameplay state.

1. `GameHost` passes a typed `RuntimeInputMessage` to `RuntimeSession::dispatch()`.
2. `RuntimeExecutor` runs compiled programs. `FlowExecutor` owns frames, blockers and mode. Lua runs
   through `ScriptInvocationPort`.
3. Lua and Layout events call `RuntimeCapabilitySet`, then `RuntimeCommandGateway`. Unsafe changes
   queue as `DeferredRuntimeCommand`.
4. `project_publication()` builds the desired snapshot and sends it, with finite operations, to
   `PresentationRuntimePort`.
5. `settle_transaction()` updates checkpoints. Dispatch returns a `RuntimePublication` and events.
6. `RuntimePresentationBridge` loads required assets and starts backends. Completions return as later
   inputs.

New game, reset, load and rollback build a separate candidate with a new Lua VM. The live game stays
until the candidate is accepted.

## Main files

In `engine/src/runtime/`:

- `runtime_session.cpp`: dispatch, input handling, commands, publication
- `runtime_session_presentation.cpp`, `runtime_session_audio.cpp`: operation requests and completions
- `runtime_session_lifecycle.cpp`, `running_game.cpp`: creation, restore, candidates
- `runtime_executor.cpp`: Scenes; `runtime_executor_{room,dialogue,interaction,map}.cpp`: the rest
- `flow_executor.cpp`: frames and blockers
- `runtime_command_gateway.cpp`, `runtime_capabilities.cpp`: semantic API and permission checks
- `runtime_world.cpp`, `shared_evaluator.cpp`: live Rooms, Characters and Interactables; Conditions
- `runtime_checkpoint_service.cpp`, `typed_save_slot_store.cpp`: checkpoints, rollback, slots
- `session_restore.cpp`: saved state to live state
- `player_profile_repository.cpp`, `runtime_profile_progression.cpp`: profiles
- `flow_prediction.cpp`: likely next assets

Elsewhere: inputs in `engine/include/noveltea/core/runtime_messages.hpp`, ports in
`engine/include/noveltea/runtime/runtime_ports.hpp`.

## Common changes

### Add something to the save file

Custom values on a Room, Character or Interactable are usually Trait Properties, which are already
saved. Add a field only for engine behavior.

1. Add live state and its mutation to `engine/include/noveltea/core/session_state.hpp` and
   `engine/src/core/session_state.cpp`. Remove it when its owner ends.
2. Add the saved form to `SaveState` in `engine/include/noveltea/core/save_state.hpp`.
3. Copy live to saved in `make_save_state()`, `engine/src/core/save_state.cpp`.
4. Encode and decode it in `engine/src/core/save_state_codec/`: `state_codec.cpp`, `flow_codec.cpp`
   or `presentation_codec.cpp` (whose result struct is in `internal.hpp`). World state goes in
   `state_codec.cpp`.
5. Reject bad values and references in `validation.cpp` there.
6. Rebuild it in `FlowExecutor::restore_session()`, `session_restore.cpp`. Remap frame owners.
7. Add a new top-level `SaveState` field to `snapshot_accounted_bytes()` in
   `runtime_checkpoint_service.cpp`. Rollback then works, because it stores `SaveState` values.
8. Call `RuntimeSession::record_structural_mutation()` when it changes, or `record_time_mutation()` if
   it only advances with the clock.
9. If playback must resume, readmit it as `admit_restored_cinematics()` does.
10. If saves gain a dependency on authored declarations, update
    `tools/project_authoring/native_compiled_project_save_contract.cpp`.
11. List new producer or reader files under `save-file` in
    `cmake/schema_version_policy/contracts.tsv`. Do not add defaults for old saves.
12. Extend `tests/core/save_state_tests.cpp` and `tests/script/typed_runtime_session_*_tests.cpp`.

### Add a presentation feature

First choose [state or operation](STATE_AND_PLAYBACK.md#presentation-hand-off). Then follow
[the full route](PRESENTATION_FEATURE_ROUTE.md) from Scene or Lua to the backend and back.

### Change when checkpoints or autosaves happen

1. Read [the checkpoint rules](STATE_AND_PLAYBACK.md#checkpoints).
2. Change timing in `RuntimeCheckpointService::settle()`, and autosave writing in
   `fulfill_deferred_autosave()`, both in `runtime_checkpoint_service.cpp`.
3. To change which effects block a checkpoint, edit `normalize()` in
   `engine/src/presentation/presentation_coordinator.cpp`.
4. Test in `tests/script/runtime_checkpoint_service_tests.cpp` and
   `tests/core/presentation_coordinator_tests.cpp`.

### Add a runtime input

1. Add it to `RuntimeInputMessage` and handle it in `RuntimeSession::apply_input()`.
2. For the editor or tests, add it to `engine/src/core/editor_runtime_protocol.cpp` and
   `editor/src/shared/preview-protocol.ts`.
3. For authored tests, add it to `editor/src/shared/project-schema/authoring-tests.ts` and
   `tools/editor_tool/native_cli_test_catalog.cpp`.
4. For player UI, send it from `engine/src/ui/rmlui/runtime_ui_action_gateway.cpp`.
5. Test in `tests/script/typed_runtime_session_*_tests.cpp` and
   `tests/core/editor_runtime_protocol_tests.cpp`.
6. Update [preview communication](../editor/preview/ENGINE_PREVIEW_COMMUNICATION.md) and
   [Test](../engine/TEST.md). Say there whether saved tests can record it.

### Add a player setting

Settings belong to the player profile, never to a save. Follow
[these steps](PLAYER_PROFILES.md#add-a-setting).

## Rules

- `SessionState` is the only gameplay truth. Never save backend, Lua VM or RmlUi state.
- Durable Particle Emitter `emitting` overrides save sparsely in `stageNodes.particleEmitting`
  (omitted when absent or cleared). `oneShot` rearms strictly on resolved `emitting: false -> true`
  transitions (plus mount/restore). Passive Save keeps live pools untouched; Load, Rollback,
  Semantic Skip and remount reconstruct durable state and reset buffers, running `prewarmSteps`
  only when `emitting` is `true`. Disposable `trigger-particle-burst` and `node:emit_burst(count)`
  cues are never saved and are suppressed during Semantic Skip.
- Never call `dispatch()` from inside a dispatch. Queue an input or command.
- Change Rooms, Characters and Interactables through `RuntimeWorld`.
- Completions must match the exact operation, owner and handle.
- Validate before mutating; a failed candidate leaves the live game unchanged.
- Saves accept only the current format and a matching Save Contract.
- Prediction never affects gameplay. Never skip its requirement discovery to save time; that drops
  prediction facts.
- Keep Lua, SDL, bgfx, RmlUi and JSON types out of this module.

## Testing

Build and run what you touched, as described in [Build and Verify](../build/BUILD_AND_VERIFY.md):

- `noveltea_runtime_tests`: checkpoints, slots, profiles, world, Conditions
- `noveltea_presentation_tests`: Flow, save codec, coordinator (`tests/core/`)
- `noveltea_script_lua_tests`: whole sessions (`tests/script/typed_*`)
- `noveltea_host_tests`: `GameHost`, candidates, audio adapter, editor protocol
- `noveltea-schema-version-policy`: after save changes

## Read more

- [State, saves and playback](STATE_AND_PLAYBACK.md): what is saved, rollback, recording, replay
- [Execution and capabilities](../architecture/RUNTIME_EXECUTION_AND_CAPABILITY_SPEC.md): transaction
  order, command or capability rules
- [Presentation feature route](PRESENTATION_FEATURE_ROUTE.md): finite operations and completions
- [Audio playback](AUDIO_PLAYBACK.md): loops, filters, ducking, seeking
- [ADR 0028](../adr/0028-voice-playback-prepared-speech-tracks-and-dialogue-reveal-authority.md) — accepted design for Voice playback and Dialogue reveal, pending implementation
- [Cinematic playback](CINEMATIC_PLAYBACK.md): full-screen video
- [Player profiles and settings](PLAYER_PROFILES.md): progression, unlocks, preferences
- [Flow prediction](FLOW_PREDICTION.md): prefetching ahead of Flow
- [Capability inventory](../architecture/RUNTIME_CAPABILITY_DISPOSITION.md): owner and tests per
  feature, and rejected legacy behavior
- [Package export](PACKAGE_EXPORT.md): the package a game loads from
- [Developer debugging](DEVELOPER_DEBUGGING.md): console, trace, snapshots
- [Interactive gameplay roadmap](plans/INTERACTIVE_GAMEPLAY_ROADMAP.md): active camera, spatial controller, speech/lip-sync, and 3D interaction plans
