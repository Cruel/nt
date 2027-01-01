# State, Saves and Playback

Read this when changing what the game remembers, how saves and rollback behave, or how recorded input
is replayed. For the steps to add a saved field, see the
[runtime guide](OVERVIEW.md#add-something-to-the-save-file).

## State

`SessionState` in `engine/include/noveltea/core/session_state.hpp` is the only mutable gameplay
state. The Compiled Project never changes.

- Rooms, Characters and Interactables are read and changed through `RuntimeWorld`. It stores nothing
  itself.
- Variables are Global Properties. Setting one stores an override of the authored default.
- An Identity Property resolves in this order: runtime override, authored value, Trait default,
  the default of its declaration, then a typed "missing" result.
- Each presentation record has a stable identity and one owner: a Scene invocation, the current Room
  visit, a named Room, the session, or the shell. The record ends with its owner. Named-Room records
  stay stored while the player is elsewhere.
- Room overlays are ordinary Layout records owned by the Room.
- UI receives value views and stable IDs. It changes gameplay only by sending inputs.
- Map focus, pan and zoom belong to each `<nt-map-view>`. A Layout can keep them by saving them in a
  Layout State Slot.

**Pause.** `gameplay_paused` is the value set by the game. `effective_gameplay_pause` also covers
visible Layouts that pause, platform suspension and engine suspension. It is derived and never saved.
Clearing one source does not clear another.

**Room transitions.** The current Room changes at the commit point, but Flow keeps the transition
frame until its animation and after-effects finish, so gameplay input stays blocked. A rejected
transition is marked rejected before its rejection program runs. The save records that stage, so
restore continues the program and does not evaluate the guard again.

**Physical input.** Mounted Layouts are asked first, from the top plane down. A consumed event or a
`Modal` Layout stops there. `BlockGameplay` lets lower Layouts see the event, but not gameplay.

## Presentation hand-off

A visual or audio feature is either **desired state** or a **finite operation**.

| | Desired state | Finite operation |
| --- | --- | --- |
| Examples | Actor, Layout, looping music | Fade, camera move, one-shot sound |
| Lives in | `SessionState`, then the snapshot | `PresentationCoordinator` |
| Saved | Yes | No, except asynchronous cinematics |
| Ends | When changed or its owner ends | When the backend reports completion |

If the result must still be there after loading, it is desired state. A fade to a new background uses
both: the new background is state, the fade is an operation.

An awaited operation blocks new checkpoints until it ends. "Running" reports never complete anything.
Skip ends an operation through its normal completion. Reset and load end it without reporting success.

`GameHost` settles completions in the frame that reports them. Work started by that settlement begins
in the next frame.

## Saves

`SaveState` in `engine/include/noveltea/core/save_state.hpp` is a typed snapshot. Its codec is strict:
unknown or missing fields are errors.

**Compatibility.** A save loads only if the Project identity and the Save Contract match. The compiler
derives the contract from the declarations saves depend on
(`tools/project_authoring/native_compiled_project_save_contract.cpp`). The Project version is only
information. There is no migration, repair or partial load.

**Saved:** Property overrides, world state, Flow frames and logical waits, detached Scenes, history,
the Text Log, random position, desired presentation, Layout State Slots, execution provenance, and
asynchronous cinematics with their playback position. Saved references are stable IDs, never list
positions or screen coordinates. Localized text is saved as its Message ID and arguments
(`CapturedMessageOccurrence`) with the source-language text, so a load shows it in the current language.

**Never saved:**

- Lua VM, coroutine, callback and playback-handle state
- RmlUi elements, focus, and cursor requests
- backend handles, GPU resources, and loop or animation phase
- progress of finite operations, one-shot audio, and `startMs` hints
- gameplay pause: a loaded game always resumes
- shell-owned records, menus and player settings
- Room defaults that can be rebuilt from the Compiled Project

Loops therefore restart at their beginning after a load.

**Owners.** Restore creates new runtime IDs. Every saved owner is remapped through the same frame map,
for foreground and detached stacks alike.

**Localized text.** Saves keep the Message identity and its captured arguments, not the player's
language. Restore and language changes produce the text again without running Lua again.

### Checkpoints

`RuntimeCheckpointService` keeps one retained checkpoint, taken after a dispatch settles.

- It is replaced only at a safe point. Awaited operations, gameplay voice and effects, text reveal and
  suspended Lua all block replacement. The previous checkpoint stays valid.
- A Dialogue Line can checkpoint at its clean entry while the host still reports reveal or fade
  for the text it supersedes. This includes Room descriptions and Lines left through an Interrupt
  or Statement Navigation. Live text and other causal presentation operations still block capture.
- Structural changes are captured at once. Changes caused only by time are captured at most once per
  second of game time.
- A **manual save** or **quicksave** writes the retained checkpoint immediately. It never captures the
  live state.
- An **autosave** waits for the next new checkpoint, and keeps that one for retry if writing fails.
- Quicksave has its own slot, `TypedSaveSlotId::quicksave()`.
- Thumbnails are captured only after a slot is written. They are attached only if the slot still holds
  the same save, so they never recreate or overwrite a slot.

### Rollback

The service also keeps a rollback timeline in memory, made of `SaveState` values.

- Entries are added at text, choice, Room idle and pre-Activity waits.
- Going back and then acting drops the forward entries.
- The Project's `settings.rollback` sets limits and which boundaries can be crossed. Old entries are
  dropped first. An entry larger than the memory budget is skipped with a warning.
- `noveltea.rollback.block()`, or `blockRollback` on a Line or Scene step, clears earlier history.
- Text Log rows have occurrence IDs that are never reused. A row can be jumped to only while its
  checkpoint is retained.
- If a causal barrier blocks entry capture until a Line fires a cue or advances its reveal, that
  visit cannot become a Rollback target later.
- Rollback is refused with `rollback.target_unavailable` while anything blocks a new checkpoint, such as a
  line's Voice that is still playing.
- Several rollback requests in one frame become one restore.
- Rolling back to an Activity stays before it until the player continues. A normal load enters it.

## Replacing the running game

New game, reset, load and rollback build a candidate `RunningGame` with a new Lua VM.

1. Certify Lua, load modules, run Bootstrap, freeze hooks.
2. Create or restore the session, then run On Game Ready.
3. New game and reset also run the entrypoint. Opening or returning to Title does not: it only publishes the
   first state, and Start runs the entrypoint once. Load does not either: it never repeats the entrypoint, Room
   lifecycle, crossed cues or completed steps.
4. Load required assets and prepare the presentation, including the snapshot any restored transition
   started from.
5. Commit. The old session is destroyed before its VM.

If any step fails, the old session, VM, publication, audio and rollback history stay as they were. The
frontend VM used by Layouts is separate and is not replaced.

Tools can restore without a save slot through `RuntimeSession::restore_structured()`.

## Playback and recording

Tests, the recorder and the editor preview use the same `dispatch()` inputs as a live game.

- **Authored tests** are described in [Test](../engine/TEST.md). A Test with a selector click runs
  through real RmlUi hit testing. Other Tests run without UI. Both use the same expectations and
  report.
- An uncaught Lua error in a Layout callback fails the run as `tooling.ui_test_rmlui_error`.
- `FastForwardInput` runs gameplay in order, triggers each cue once and settles skippable waits. It
  stops at choices and other real barriers.
- The editor protocol for these inputs is in
  [preview communication](../editor/preview/ENGINE_PREVIEW_COMMUNICATION.md). Update that document
  when the protocol changes.
- Accepted Stage Controller batches are recorded natively by
  `RuntimeSession::recorded_controller_batches()`. Saved tests and the editor recorder cannot store
  them yet.
- Audio replay rules are in [Audio playback](AUDIO_PLAYBACK.md#replay).

## Language changes

Text, fonts and visible images change together, or not at all. Audio that is already playing follows
afterwards without restarting the gameplay operation. A cinematic picks its files when it starts and
keeps them until it ends. Audio details are in
[Audio playback](AUDIO_PLAYBACK.md#language-changes).
