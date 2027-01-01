# Presentation Feature Route

How a visual or audio request travels from authored content to a backend, and how its completion
returns. Use this list when adding a Scene step, Lua call or effect. Play Video is a complete example:
search for `PlayVideo`.

First decide which kind of feature it is:

- **Desired state** stays until changed and is saved: an actor, Layout, looping music.
- **Finite operation** starts, runs and ends: a fade, a camera move, a one-shot sound.

## 1. Authored input

For a Scene step:

1. Authoring schema: `editor/src/shared/project-schema/authoring-scenes.ts`
2. Compiled schema: `editor/src/shared/project-schema/compiled-project.ts`
3. Editor form: `editor/src/renderer/editors/scenes/SceneEditor.tsx`
4. Native checks and compilation: `tools/project_authoring/dialogue_scene_semantics.cpp`,
   `tools/project_authoring/native_authoring_programs.cpp`, and
   `tools/project_authoring/native_flow_prediction.cpp` if it uses assets
   - New asset references also need `tools/project_authoring/native_runtime_artifact.cpp` (package
     contents) and
     `editor/src/shared/project-schema/authoring-graph-field-metadata-review.ts` (reference tracking).
   - Optional fields with defaults also need
     `editor/src/shared/project-workspace/sparse-record-yaml-source.ts`.
5. Instruction type: `engine/include/noveltea/core/compiled_project.hpp`
6. Decoding and validation: `engine/src/core/compiled_project_codec/scene_decoder.cpp`,
   `engine/src/core/compiled_project_validation.cpp`
7. Execution: the instruction visitor in `engine/src/runtime/runtime_executor.cpp`

For Lua:

1. Contract: `engine/contracts/lua-api.json`
2. Binding: `engine/src/script/lua/bind_runtime_capabilities.cpp`
3. Permission check: `RuntimeCapabilitySet` in `engine/src/runtime/runtime_capabilities.cpp`
4. Request: `RuntimeCommandGateway` in `engine/src/runtime/runtime_command_gateway.cpp`
5. If the session must act at once: the `RuntimeSession` override, usually in
   `engine/src/runtime/runtime_session_presentation.cpp`

Scene and Lua must meet at the same state change or pending operation. Do not build two paths.

## 2a. Desired state

1. Store it in `SessionState`: `engine/include/noveltea/core/session_state.hpp`.
2. For Lua, add a command to `DeferredRuntimeCommandPayload` in
   `engine/include/noveltea/runtime/runtime_commands.hpp` and run it in
   `RuntimeSession::execute_deferred_command()`.
3. Add it to `RuntimePresentationSnapshot` in
   `engine/include/noveltea/core/runtime_presentation_contracts.hpp`.
4. Project it in `engine/src/presentation/runtime_presentation.cpp`.
5. Save it: follow [the save steps](OVERVIEW.md#add-something-to-the-save-file).

The backend reads the snapshot. There is no completion.

## 2b. Finite operation

1. Add a `Pending…Operation` to `PendingPresentationOperation` in
   `engine/include/noveltea/runtime/runtime_executor.hpp`. Stage it with
   `stage_pending_presentation()`, together with the state before the change.
2. Turn it into a typed operation in `materialize_operation()`,
   `engine/src/runtime/runtime_session.cpp`.
3. Declare the operation and its effect in
   `engine/include/noveltea/core/presentation_operation_contracts.hpp`.
4. Convert it in `lower_finite_operation()`,
   `engine/src/presentation/presentation_operation_requests.cpp`.
5. Validate and classify it in a `normalize()` overload,
   `engine/src/presentation/presentation_coordinator.cpp`. With a completion it blocks checkpoints
   (`CausalBarrier`); without one it is `Disposable`.

Audio skips these steps. `RuntimeSession::request_audio()` sends an `AudioOperation` straight to the
port.

## 3. Host and backend

`RuntimePresentationBridge` in `engine/src/runtime_presentation_bridge.cpp` implements the port.

1. Add required assets in `engine/src/assets/mandatory_asset_gate.cpp`. Nothing is delivered until
   they are ready.
2. `flush()` commits the snapshot and delivers operations. `realize()` picks the backend:

| Kind | Backend |
| --- | --- |
| Audio | `engine/src/runtime_audio_adapter.cpp`, then `engine/src/audio/` |
| Cinematic video | `engine/src/cinematic_video_host.cpp` |
| Other finite effects, including Layout fades | `engine/src/stage_transition.cpp` |

For a new effect in `stage_transition.cpp`, add a branch to `prepare_effect`, which turns the operation
into a drawable `Effect`, and draw it there. Reuse an existing effect if one fits: the finite effects
already include blends, wipes, camera shake, focus, punch and flash.

Desired world state is drawn by `engine/src/world_presentation.cpp` and the `engine/src/stage_*.cpp`
files. Layouts are mounted by `engine/src/host/presentation_layout_reconciler.cpp`.

## 4. Completion

1. The backend reports a fact: running, completed or failed.
2. `drain_backend_facts()` updates the coordinator. `terminal_input()` creates
   `CompletePresentationInput`, `CancelPresentationInput`, or the audio equivalents.
3. `GameHost` queues that input for the runtime. Do not call the session directly.
4. `RuntimeSession::complete_presentation()` in `runtime_session_presentation.cpp`, or `complete_audio()`
   in `runtime_session_audio.cpp`, checks the operation, owner and
   handle, then resumes the Scene, Dialogue or Lua call.

**Skip.** `PresentationCoordinator::fast_forward_one()` ends the active skippable operation, awaited or
not, as completed. An awaited one resumes its owner in the normal way. A primary press also skips, except in Room
Exploration on a visible target: that press activates the target and the operation runs on. A Room
transition or cinematic still takes the press. `RuntimeSession` then handles `FastForwardInput` for the rest. Carry the authored
setting in the operation's `skippable` field in step 2b.

A waiting Lua call resumes through `RuntimeExecutor::resume_script()`, then `ScriptRuntime::resume()`. If
a script never resumes, check these steps in order.

"Running" never completes anything. Skip, owner end, load and reset must each end the operation too.

## 5. Tests

- Operation rules: `tests/core/presentation_coordinator_tests.cpp`
- Session behavior, waits and saves: `tests/script/typed_runtime_session_*_tests.cpp`
- Audio and video delivery: `tests/script/runtime_audio_adapter_tests.cpp`
- Drawing of a new effect: `tests/render/world_transition_tests.cpp`
- Scene instructions: `tests/script/typed_execution_kernel_tests.cpp`
- Asset requirements: `tests/assets/structured_prefetch_tests.cpp`
- Compiled format: `editor/src/renderer/test/compiled-project-wire.test.ts`

Test an animated effect in all six situations: save and load, rollback, scrubbing in the editor, skip, replay
and pause. The `c-*` cases of the [reference fixtures](../build/SPATIAL_QUALIFICATION.md#reference-fixtures)
show one of each.
