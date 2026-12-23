# Runtime Capability Inventory

What the runtime can do, who owns each capability, and which tests prove it. Use it to find the owner
or tests of an existing behavior, and to check whether a legacy idea was already rejected.

To change behavior, start at the [runtime guide](../runtime/OVERVIEW.md). Test paths are relative to
`tests/`. `RuntimeCapabilitySet` and `RuntimeCommandGateway` carry every Lua row, so they are not
repeated.

## Scripting and host API

| ID | Capability | Owner | Tests |
| --- | --- | --- | --- |
| SCR-01 | Immediate Lua returns a typed value or a diagnostic with traceback. It cannot yield. | `ScriptRuntime` | `script/script_runtime_tests.cpp` |
| SCR-02 | Yielding Lua suspends one exact frame and invocation. Only the matching handle resumes or cancels it. Coroutines are never saved. | `ScriptRuntime`, `FlowExecutor` | `script/script_runtime_tests.cpp`, `script/typed_execution_kernel_tests.cpp` |
| SCR-03 | Waits and timers follow session time and are saved as logical records. | `RuntimeExecutor`, `FlowExecutor` | `core/shared_evaluator_tests.cpp`, `core/save_state_tests.cpp` |
| SCR-04 | Random draws, including `math.random`, use saved deterministic session state. An invalid range does not consume a draw. | `SessionState` | `core/session_state_tests.cpp`, `script/typed_runtime_session_tests.cpp` |
| SCR-05 | Lua reads typed definition summaries. A missing or wrong-kind ID fails. | `bind_typed_script_host.cpp` | `script/script_runtime_tests.cpp` |
| SCR-06 | Lua reads and writes Variables (Global Properties) with exact types. Invalid writes change nothing. | `SessionState` | `script/script_runtime_tests.cpp`, `core/session_state_tests.cpp` |
| SCR-07 | Lua reads, sets and clears identity Properties. | `RuntimeWorld`, `SessionState` | `script/script_runtime_tests.cpp`, `core/session_state_tests.cpp` |
| SCR-08 | Lua reads and changes Character and Interactable Location. Invalid destinations and containment cycles fail. | `RuntimeWorld` | `script/typed_runtime_session_tests.cpp`, `core/session_state_tests.cpp` |
| SCR-09 | Lua starts, calls, replaces, returns from and ends Flow, and requests navigation. | `FlowExecutor` | `script/script_runtime_tests.cpp`, `core/flow_executor_tests.cpp` |
| SCR-10 | Lua drives choices, exits, selection and Interactions with the same meaning as player input. | `RuntimeSession` | `script/typed_runtime_session_tests.cpp` |
| SCR-11 | Lua activates a Map Connection, which queues ordinary navigation. Map view state belongs to the Layout. | `RuntimeCommandGateway` | `script/typed_map_execution_tests.cpp` |
| SCR-12 | Lua sets reserved Layout slots and mounts custom Layouts with owner, policy and optional fades. | `RuntimeCommandGateway`, `RuntimeLayoutManager` | `script/typed_runtime_session_tests.cpp`, `ui/runtime_layout_manager_tests.cpp` |
| SCR-13 | Lua pauses, resumes and queries gameplay. Pause is not saved. | `SessionState` | `core/gameplay_pause_tests.cpp`, `script/typed_runtime_session_tests.cpp` |
| SCR-14 | Lua controls desired Music and Ambience separately from one-shot playback. | `RuntimeSession`, `RuntimeAudioAdapter` | `script/runtime_audio_adapter_tests.cpp` |
| SCR-15 | Lua sends a notification. A failed command is reported. | `RuntimeSession` | `script/script_runtime_tests.cpp` |
| SCR-16 | Lua appends to or clears the Text Log with validated metadata. | `SessionState` | `script/typed_runtime_session_tests.cpp` |
| SCR-17 | Save, load and autosave use typed slots. Failure leaves the live game unchanged. | `RuntimeCheckpointService` | `script/runtime_checkpoint_service_tests.cpp` |
| SCR-18 | The Bootstrap Module runs before the entrypoint and cannot yield. Failure starts nothing. | `RunningGame` | `script/compiled_runtime_tests.cpp` |

## Gameplay execution

| ID | Capability | Owner | Tests |
| --- | --- | --- | --- |
| FLOW-01 | One frame stack with ordered calls, returns, replacement, blockers and faults. | `FlowExecutor` | `core/flow_executor_tests.cpp` |
| ROOM-01 | Room entry runs its hooks in order and commits once, or fails without a half transition. | `RuntimeExecutor`, `FlowExecutor` | `script/typed_room_execution_tests.cpp` |
| ROOM-02 | Player, Lua, Map and playback navigation share one path with stable exit IDs. | `RuntimeSession` | `script/typed_runtime_session_tests.cpp` |
| ROOM-03 | Placement, visibility and selection produce a typed Room view. Invalid state is rejected. | `RoomPresentationResolver` | `script/typed_room_execution_tests.cpp` |
| MAP-01 | A Map shows Room topology and holds no gameplay state. | `RuntimeExecutor` | `script/typed_map_execution_tests.cpp`, `ui/rmlui_custom_components_tests.cpp` |
| DIA-01 | Dialogue runs blocks, segments, effects, conditions, redirects and choices. | `runtime_executor_dialogue.cpp` | `script/typed_dialogue_execution_tests.cpp` |
| DIA-02 | Choice visibility, show-once and stale-choice rejection are deterministic. | `runtime_executor_dialogue.cpp` | `script/typed_dialogue_execution_tests.cpp` |
| DIA-03 | Line and choice logging follows Project and item settings. | `runtime_executor_dialogue.cpp` | `script/typed_dialogue_execution_tests.cpp` |
| DIA-04 | A return resumes the exact caller position. A failed effect does not advance. | `FlowExecutor` | `script/typed_dialogue_execution_tests.cpp` |
| SCN-01 | Scene runs every instruction type in order. | `runtime_executor.cpp` | `script/typed_execution_kernel_tests.cpp` |
| SCN-02 | A Scene failure keeps its cursor. A stale resume changes nothing. | `runtime_executor.cpp` | `script/typed_execution_kernel_tests.cpp` |
| INT-01 | Interactions match by selector, containment tier, Guard and priority. An equal winner is a fault. | `runtime_executor_interaction.cpp` | `script/typed_interaction_execution_tests.cpp` |
| INT-02 | A winning Interaction applies its mutations atomically, with at most one final action. Fallback is impossible after commit. | `runtime_executor_interaction.cpp` | `script/typed_interaction_execution_tests.cpp` |

## Data and messages

| ID | Capability | Owner | Tests |
| --- | --- | --- | --- |
| DATA-01 | Variables have typed defaults. Overrides are saved. | `SessionState` | `core/session_state_tests.cpp` |
| DATA-02 | Identity Properties resolve as described in [State](../runtime/STATE_AND_PLAYBACK.md#state). Trait conflicts are compile errors. | `RuntimeWorld` | `core/session_state_tests.cpp` |
| DATA-03 | Saves hold typed logical state only. | `SaveState` codec | `core/save_state_tests.cpp` |
| DATA-04 | Runtime messages are closed typed values. JSON exists only in external adapters. | `runtime_messages.hpp`, `editor_runtime_protocol.cpp` | `core/editor_runtime_protocol_tests.cpp` |
| DATA-05 | The Compiled Project is the only gameplay definition source, with the same bytes everywhere. | `tools/project_authoring/` | `core/compiled_project_wire_tests.cpp` |

## Text, presentation, editor and export

| ID | Capability | Owner | Tests |
| --- | --- | --- | --- |
| TXT-01 | ActiveText parses markup, reveals whole graphemes and computes effects. | `engine/src/active_text.cpp` | `ui/active_text_tests.cpp` |
| TXT-02 | ActiveText shapes and wraps before reveal, with page breaks and hit testing. | `active_text_layout.cpp` | `ui/active_text_layout_tests.cpp`, `ui/active_text_playback_tests.cpp` |
| TXT-03 | Text reaches RmlUi and bgfx as data snapshots with explicit material roles. | RmlUi custom components | `ui/rmlui_custom_components_tests.cpp` |
| PRE-01 | Layers, input, pause, transitions and operations are coordinated outside gameplay state. | `RuntimePresentationBridge`, `PresentationCoordinator`, `RuntimeLayoutManager` | `core/presentation_coordinator_tests.cpp` |
| EDT-01 | Full preview runs the compiled artifact with typed debugging, recording and replay. | [Preview](../editor/preview/ENGINE_PREVIEW_COMMUNICATION.md) | `core/editor_runtime_protocol_tests.cpp` |
| EXP-01 | Package, platform and CLI export use the compiled artifact and publish atomically. | [Export](../editor/export/EXPORT_AND_PACKAGING.md) | Editor export tests |

Font resolution, fallback and synthetic styles (TXT-04) are a separate
[plan](../rendering/plans/ACTIVE_TEXT_FONT_RESOLVER_IMPLEMENTATION_PLAN.md). Signing and platform
identity (EXP-02) belong to export.

## Outside gameplay

- **EDT-02:** record previews are editor tooling. They do not define runtime state.
- **TOOL-01:** a legacy importer does not exist. If requested, it would be a separate editor-only tool.
- **TOOL-02:** categories, tags, preview selections, test drafts and export profiles stay out of the
  compiled gameplay data.

## Rejected legacy behavior

Do not add these back.

| ID | Rejected | Reason |
| --- | --- | --- |
| REJ-01 | Generic entity JSON changes, JSON property bags, arbitrary record load or save | They bypass declarations, diagnostics and save ownership. |
| REJ-02 | Numeric entity tags, generic collection-and-ID references, raw indexes or pointers as identity | Strong IDs prevent mixing domains. |
| REJ-03 | Legacy constructors, positional selection arrays, `ObjectList`, a fake player object | Typed Interactables and Locations replace them. |
| REJ-04 | Gameplay `extends`, editor-tree parents, flattened inherited values | Trait attachments replace them. |
| REJ-05 | Script entrypoint entities, JavaScript, autorun scanning, duplicate `Game.*` implementations | Lua modules and one Bootstrap Module replace them. |
| REJ-06 | Legacy package fallback, second schemas or codecs, runtime importers, other controllers | The compiled artifact and strict save codec are the only sources. |
| REJ-07 | Porting SFML or Qt classes by name | bgfx, RmlUi and Electron adapters work from typed state. |
| REJ-08 | Guessing item counts from legacy lists or properties | Interactable Instances have typed quantities. |

INT-03, legacy Action and Object behavior, is fully covered by INT-01, INT-02, SCR-08 and ROOM-03.
