# Runtime Execution and Capability Specification

These rules are normative. They apply from a loaded, validated Compiled Project to a settled
publication. For file locations and common changes, start at the
[runtime guide](../runtime/OVERVIEW.md). Exact types are in the headers under
`engine/include/noveltea/runtime/`.

## Terms

- **Running game:** one immutable loaded package joined to one runtime session (`RunningGame`).
- **Runtime session:** the only owner of mutable gameplay execution (`RuntimeSession`).
- **Runtime executor:** runs compiled programs against the session's state (`RuntimeExecutor`).
- **Capability:** a typed query or command offered to Lua, a Layout event or tooling. It never exposes
  a backend object.
- **Dispatch transaction:** the processing of one input, from admission to publication.
- **Immediate mutation:** a validated change that is safe during the current instruction.
- **Deferred runtime command:** typed runtime work that waits for a safe boundary.
- **Runtime event:** a one-time ordered output: a notification, a save outcome or an observation.
- **Runtime publication:** an immutable, coherent view of one settled state.

## Foundational rules

1. Each running game has one mutable session. `SessionState` is the only gameplay state.
2. `CompiledProject` and its programs never change.
3. Rooms, Characters and Interactables are accessed through `RuntimeWorld`.
4. Flow alone changes frames, continuations, blockers and mode. Other mutations need not pass through
   Flow.
5. Frontends call capabilities. They never receive `Engine`, `SessionState`, renderer, RmlUi, audio or
   platform objects.
6. Runtime-owned commands stay in the runtime. They never go out to the host and come back.
7. One dispatch produces at most one publication.
8. Presentation and audio operations are accepted before the checkpoint for that dispatch is settled.
9. No checkpoint is taken in the middle of a dispatch.
10. Backend, Lua VM, coroutine, callback, RmlUi and platform state never enter `SessionState` or
    `SaveState`.
11. Failures are typed results or diagnostics. No C++ exceptions or compiler RTTI.
12. No other component may keep a competing copy of save state, mutation tracking or publication
    revision.

## Ownership

```text
RunningGame
  ├── LoadedCompiledPackage          immutable
  └── RuntimeSession                 mutable
        ├── SessionState
        ├── RuntimeExecutor          holds RuntimeWorld
        ├── FlowExecutor
        ├── RuntimeCommandGateway
        ├── RuntimeCheckpointService
        └── deferred commands, operation IDs, publication

Borrowed, and must outlive the session:
  ScriptInvocationPort     implemented by ScriptRuntime (Lua)
  PresentationRuntimePort  implemented by the host and presentation bridge
  TypedSaveSlotStore       save bytes
```

The host creates and connects these objects explicitly. Do not add globals, singletons or service
locators. Missing wiring is rejected before a session exists.

`SessionState` groups its data into Flow, gameplay, presentation, history and time families. These are
private value types, not services. Their mutations use typed, validated methods.

### Runtime World

`RuntimeWorld` borrows the Compiled Project and `SessionState`. It is not a second state store.

- `resolved_configuration()` gives the effective configuration of a declared or runtime-created
  instance. `resolve_property()` gives its Properties.
- The native compiler resolves Archetype chains. The runtime can create an instance from an Archetype,
  a definition or another instance, but does not perform inheritance.
- An instance keeps the configuration it was created with. Cloning copies the source's current
  configuration; later changes to the source do not follow.
- Clearing a structural overlay restores the creation configuration.
- Structural changes check all affected live references first and fail without partial changes.
- Runtime code uses only compiled vocabulary. It cannot invent declarations, resources or programs.
- Only runtime-created instances can be destroyed. Destruction fails while anything still refers to
  the instance. It never cascades.

## Dispatch transaction

`RuntimeSession::dispatch()` performs these steps:

1. Reject a nested dispatch.
2. Check that the input is allowed now, then apply it.
3. Run Flow until it blocks, ends, faults or reaches the budget.
4. Drain deferred commands in FIFO order at safe boundaries. Continue Flow if a command made it
   runnable.
5. Project the presentation snapshot, reconcile it through the port, and have the port accept finite
   operations.
6. Build at most one publication.
7. Settle the checkpoint, now that operation acceptance and mutations are known.
8. Return ordered events and diagnostics.
9. Accept or discard the player-profile draft.

Nested Lua, Flow and commands join the same transaction. UI and adapters cannot control transaction
depth. Completions arrive as later inputs.

**Budgets.** Instructions and command drains are limited. Reaching the instruction budget may still
publish a valid state. A command cycle that keeps creating commands is rejected.

**Faults.** An execution fault stops gameplay until reset or load.

**Input results.** An input is `Handled`, `Unhandled` or `Failed`. Unhandled input changes nothing.
Warnings do not turn a handled input into a failure.

## Mutations

Every successful mutation records its impact once, in `MutationImpactJournal`. A rejected mutation
records nothing and changes nothing. Frontends do not record impact for another owner.

**Immediate mutations** cannot invalidate the running instruction: Property writes, text-log entries,
random draws, pause. They are atomic and never run Flow, call a backend or publish.

**Deferred commands** are the closed `DeferredRuntimeCommandPayload` variant: Flow changes,
navigation, world-location changes, scoped presentation changes.

- They are validated when requested. An invalid command is not queued.
- They hold typed values and source context, not callbacks or JSON.
- They run only after the current instruction or callback has returned. The active frame is never
  replaced while its instruction is executing.
- They have no host request identity and do not appear in the external protocol.

When unsure whether a mutation is safe immediately, defer it.

## Capabilities

`RuntimeCommandGateway` implements the semantic operations. `RuntimeCapabilitySet` checks the profile
and generation, then calls it.

- Queries read definitions or current state and change nothing.
- Commands validate, then mutate or queue. They never return backend objects or dispatch recursively.

### Profiles

The engine picks a profile when it creates a context. Authors and Lua cannot choose or raise it. The
exact groups per profile are in `engine/contracts/lua-api.json`, under `profiles`.

| Profile | Used for | Limits |
| --- | --- | --- |
| `GameplayScript` | Scene, Dialogue, Interaction scripts | The only profile that may yield, and only from a yielding call site |
| `OnGameReady` | Hook after create, reset or restore | Read-only |
| `SynchronousExpression` | Conditions and text | Read-only; no random draws or audio |
| `RoomComposition` | Room and Stage resolve hooks | Read-only, plus a draft that ends with the call |
| `GameplayLayoutEvent` | Gameplay Layout handlers | Commands allowed; profile writes need a lease for that callback |
| `ActivityLayoutEvent` | Gameplay Layouts while a Stage Activity runs | All gameplay queries; cursor commands only |
| `ShellLayoutEvent` | Title, pause, save and settings Layouts | Save, Game and cursor commands only |
| `StaticLayoutInitialization` | Static Layout setup | Read-only |
| `StageControllerAmbient`, `StageControllerActivity` | Stage Controllers | See `engine/contracts/stage-controller-api.json` |
| `Tooling` | Preview, debugger, tests | Internal; never documented for authors |

## Scripts

The runtime defines `ScriptInvocationPort`; the Lua module implements it. The runtime never includes
Lua or sol2 headers.

- Bindings validate arguments before any mutation, use strong IDs, and return explicit failures.
- Bindings never capture session, renderer, audio, RmlUi, platform or save-store pointers.
- Every call checks that its capability generation is current. Load, reset and reload revoke it and
  cancel suspended invocations.
- Only yield-capable invocations may suspend. Conditions, text, Room composition, certification and
  queries may not.
- Coroutines are never saved. A suspended script blocks new checkpoints.
- A completion must match the owner, exact handle, session generation and expected kind. Otherwise it
  changes nothing.

## Presentation port

`PresentationRuntimePort` accepts snapshots and operations synchronously. Backends may finish later.

- A newly accepted barrier is visible to the same dispatch's checkpoint.
- Completion returns as a runtime input. RuntimeUI does not broker it.
- The runtime does not call renderer, RmlUi, audio or tween services.
- Operation IDs are allocated by the session.

## Publication

- All parts come from the same settled state. No backend progress is read to build them.
- Revisions start at one and only increase.
- Consumers must not combine parts from different revisions.
- Creation, reset and load publish a complete state. A dispatch with no visible change may omit it.
- The host applies the snapshot, then UI and observations, then events. It queues completions for a
  later dispatch.

Checkpoint, load and candidate-replacement behavior is in
[State, saves and playback](../runtime/STATE_AND_PLAYBACK.md).

## Threads

The session, Lua and all state mutation run on one owner thread. Other threads post typed inputs to it.
Capability objects are not thread-safe.

## Dependencies

- Domain code includes no runtime, Lua, SDL, bgfx, RmlUi, audio or platform headers.
- Runtime code depends on domain contracts and abstract ports.
- Lua and presentation code depend on runtime contracts, not on each other or on RuntimeUI.
- The host connects the implementations. JSON stays in codecs and protocol adapters.
