# Domain Collections and Relationships

## Collection disposition

Reference for the [domain model](CORE_DOMAIN_MODEL.md): what each authored collection becomes, and rules that connect several of them. Authoring records are source on disk. Compiled values are strict `noveltea.compiled.project` data. Mutable values belong to `SessionState` unless marked tooling-only. `editor/src/shared/project-schema/authoring-collections.ts` is the list of collections.

| Authoring collection/section | Authoring owner | Compiled representation | Runtime disposition |
| --- | --- | --- | --- |
| Project root/settings | Editor project/compiler | Compiled root, settings, Bootstrap Module reference, entrypoint, indexes | Immutable project-owned configuration; root is not an entity |
| Property state (not a collection) | Variables plus owner-local record/Feature/Instance declarations and reusable Trait/Archetype/definition contracts | Global and exact-owner `PropertyDefinition`s plus embedded owner contracts/assignments | One sparse override store for authored overrides and schema-less dynamic keys; every stored value is checkpoint/save state |
| Traits | Capability/configuration declarations over ordinary Properties | `TraitDefinition`s plus per-definition Trait attachments | Immutable metadata/configuration; values resolve through the Property system |
| Archetypes | Same-kind reusable Room/Character/Interactable configuration chains | Applied to each declared record that uses one, and also kept fully resolved as `ArchetypeDefinition` | Template for records created while the game runs; no gameplay identity, Location, or mutable state of its own |
| Variables | Editor-facing Global Property declarations/defaults | Lowered into `properties[]` with `scope: global` | Same Global Property resolver/override store; no separate Variable runtime state |
| Characters | Character records | `CharacterDefinition` | Immutable definition; presented instances are `ActorState` |
| Scenes | Scene records and strict steps | `SceneDefinition` + `SceneProgram` | Scene flow frame and logical waits |
| Dialogues | Dialogue graph records | `DialogueDefinition` + `DialogueProgram` | Dialogue frame, show-once/history state |
| Rooms | Room records, placements, exits, hooks | `RoomDefinition` | Active Room, visits, RoomTransition frames |
| Interactables | Interactable records and declared Instances | `InteractableDefinition` and `InteractableInstanceDeclaration` | Each Instance has its own Location, enabled/visible state and Properties |
| Inventories | Containers declared by the Project or by their owner | `InventoryDefinition` | Contents follow from Instance Locations |
| Verbs | Verb records | `VerbDefinition` + default `InteractionProgram` | Immutable; fallback execution and property overrides only |
| Interactions | Ordered rules/programs | `InteractionRule` + `InteractionProgram` | Interaction frames and effects on typed state |
| Maps | Map presentation records | `MapDefinition` linked to Room exits | Focus/visibility presentation state when needed |
| Script Modules | Lua module records with Project source under `scripts/` | Script resource IDs/source references | Explicit invocation only; no entity or mutable record |
| Stages, Compositions | Stage and Composition records, plus Stages written inline in an owner | Stage and Composition definitions with typed Nodes | Mounted Stages in the presentation; saved overrides only where the owner keeps them |
| Motion Tracks, Animations | Reusable motion and sprite animation records | Prepared tracks and typed animation resources | Playback state is transient unless its owner saves a logical position |
| Assets | Asset records/import metadata | Typed resource IDs | Prepared asset registries; backend resource lifetime outside session state |
| Layouts | RML/layout source records | Typed layout resource IDs | Prepared runtime UI resources, not entities |
| Materials | Material Preset/inheritance records plus optional Project shader-source paths | Derived shader/material document and Material resource IDs | Prepared render registries, not entities; shader programs have no authored identity |
| Localization | Project locale catalogs | Compiled locale catalogs | Selected locale/fallback lookup; source catalogs immutable |
| Tests | Editor test records | Not gameplay wire data | Tooling/playback input only |
| Categories/tags/editor metadata | Editor organization | Not emitted | No runtime meaning |

Every runtime-relevant authoring collection has exactly one owner and compiled disposition above. V1 emits all valid runtime definitions; it performs no reachability pruning because approved Lua APIs may refer to stable IDs dynamically.

## Fixed relationships

### Locations, Inventories, and Room presentation

Declared Characters and Interactables each have exactly one authoritative typed Location. Character Location is `Room` or `Unplaced`; Interactable Location is `Room`, `Inventory`, or `Unplaced`. Room presence and Inventory membership are derived only from that Location. A Room placement is presentation geometry and never establishes gameplay identity or Location.

Inventories are stable named containers owned locally by the Project/session convention, Characters, Interactables, Room Features, or Interactable Features. An Inventory reference therefore includes both its owner and its owner-local `InventoryId`; a bare Inventory ID is not globally identifying. Inventory containment is acyclic. Moving an Inventory owner changes the effective world context of contained descendants without rewriting those descendants' direct Locations. Stackable/count inventory remains outside this contract and awaits an explicit item/quantity design.

Room `cast` and Interactable occurrence entries are presentation occurrences. Multiple presentation occurrences may reference the same canonical Character or Interactable identity without creating additional gameplay identities or changing that identity's Location.

### Room exits and Maps

Room exits own navigation topology. `RoomExit { RoomExitId, target RoomId, condition }` is nested Room data. A Map connection references `RoomExitRef { RoomId, RoomExitId }`; its target is derived from the exit. Selecting a location changes focus only. Selecting a connection invokes the normal Room navigation pipeline only when the exit belongs to the active Room. Maps do not grant fast travel or duplicate topology.

### Character definitions and actors

`CharacterDefinition` owns immutable identity, dialogue presentation, poses, expressions, and default resources. Scene-local `ActorSlotId` references one Character and permits multiple simultaneous slots for that Character. `ActorState` owns current pose, expression, placement, visibility, and completed logical presentation state.

### Scene and Dialogue calls

`SessionState` owns one explicit flow stack and blocker; one non-state-owning `FlowExecutor` is the sole
mutation service. It runs Scene, Dialogue, Interaction, and RoomTransition frame variants. A Scene or
Interaction call to Scene/Dialogue advances the caller and pushes a fresh child frame; Return pops it
and resumes that caller. A terminal Scene/Dialogue target tail-replaces at the same depth while
preserving the frame's return destination. A Room target replaces the chain with a RoomTransition
frame and therefore still runs the applicable Room conditions and hooks before Room mode begins. End
clears flow and enters Ended mode. Return is invalid at a direct project entrypoint, but a transient
root flow started from Room mode may Return to its captured Room.

Room and Ended modes have an empty flow stack, and Flow mode never does. Loading, faults and error screens are host
state, not gameplay modes.

Every live frame has a session-local `FlowFrameId`, a typed position in its program, and a return destination:
caller, captured Room, or none. A tail replacement gets a new frame ID. A blocker belongs to one frame and one typed
operation handle, so a late resume for another frame or handle fails without changing state. An instruction that
fails does not advance, earlier instructions are not undone, and execution stays stopped until it is aborted or the
game is reloaded.

## Traits and properties

Editor categories/tags organize source only. Trait owner kinds are Room, Character, Interactable, and Feature. Scene, Dialogue, Verb, Interaction, and Map are immutable program/vocabulary definitions and are not Property or Trait owners. A Trait owns required or optionally Defaulted typed Property contracts; it does not contribute structural fields or create a separate runtime value family. Identity Property schemas are owner-local rather than entries in a project-wide registry, so the same key may have unrelated schemas on different exact owners.

Identity Property resolution is: target runtime override, the most-specific authored Value or definition Default, configured value from an attached Trait, the declaration's own Default, then typed missing. Archetype Defaults are already part of the compiled definition. Exact Interactable Instance Values are more specific than all definition-side layers. `PropertyResolver` is the only implementation. Global Property resolution is its runtime override followed by its Variable-authored Value. Unset removes one override and resumes lookup; explicit nullable null remains a value. A write to a key with no effective authored schema creates schema-less dynamic session state instead; such values remain persisted but never become Project authoring content. Identity values never propagate between owners.

Compilation rejects missing or owner-incompatible Trait attachments, incompatible same-key schemas, conflicting Trait Defaults, and unsatisfied required members on concrete identities. Reusable definitions and Archetypes may intentionally leave required members unresolved for a more-specific concrete owner. There is no other gameplay inheritance.

## Archetypes

Declared Rooms, Characters, and Interactables may attach at most one same-kind Archetype. An Archetype may itself name at most one same-kind base Archetype, producing a single acyclic chain. Archetypes contribute immutable structural configuration, Trait attachments, and reusable Property schemas/Defaults; the declared record may author more-specific overrides on top of the resolved chain. Character `initialWorldState` and exact Interactable Instance state are identity-local and are never inherited. Clearing an override reveals the next Archetype value, while detaching materializes the current effective configuration into the declared record.

An Archetype is never a Room, Character or Interactable itself. It has no Location or mutable state and is not written into saves. The compiler resolves the whole chain. A declared record is compiled with its Archetype already applied, so nothing looks up an Archetype to read it. The compiler also keeps each resolved Archetype, because Lua and Scenes can create a Room, Character or Interactable from one. A save records which Archetype such an instance came from, and loading checks that it exists.

Verb availability and default programs are definition-local; an unhandled selected Interaction program falls back only to that Verb's own default program before the project undefined-interaction fallback.

## Startup, continuation, Lua, and saving

Entrypoint is exactly Room, Scene, or Dialogue. The Bootstrap Module is a separate synchronous import that cannot yield and must succeed before the entrypoint starts. Other Script Modules never run just because the package contains them. Continuations are exactly Scene, Dialogue, Room, Return, or End.

Conditions and Lua text expressions cannot yield. Effects and explicit script instructions may yield with an engine-owned typed handle bound to one frame. VM/coroutine state is never serialized. Opaque nonserializable suspension blocks new checkpoint promotion; only engine-defined serializable wait tokens can make a suspension checkpoint-safe. Explicit duration waits save remaining logical time. Manual saves write the latest retained safe checkpoint immediately, while autosaves defer until the first newly promoted eligible checkpoint after the request. Every persisted save is bound to the compiler-produced Save Contract for persistent declarations and checkpoint-addressable structure.
