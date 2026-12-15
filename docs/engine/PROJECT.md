# Project Root

## Contract

The project root owns identity, runtime settings, feature flags, localization, the stable Bootstrap Module reference,
entrypoint, collection indexes, and editor metadata. It is not an entity, property owner, or generic
mutation target.

Tracked authoring uses workspace v1 (`noveltea.project.workspace` version 1) rooted at a project
directory with `project.json` plus segmented record/source files. `ProjectWorkspaceService` strictly
assembles that tree into the current internal `noveltea.authoring.project` model used by editor,
compiler, graph, preview, and tests. That internal identity is not a persisted monolithic project
format. Native runtime code never parses authoring workspace source. Compilation emits strict
canonical `noveltea.compiled.project` format version 1.

## Collections

The current authoring model has collection-specific records for assets, variables, shaders,
materials, layouts, characters, rooms, interactables, verbs, interactions, dialogues, scenes, maps,
script modules, and tests, plus top-level Trait declarations backed by ordinary Properties.
Workspace-v1 persistence stores each record at its canonical stable-ID path; Layouts use an owning
directory for their companion source files and Traits are stored in `traits.json`.
Stable record IDs are unique within a collection and nested IDs within their owner.

The Project root additionally owns one canonical Project Inventory (`inventory`, displayed as
`Inventory`) and the `interactableInstances` registry. Interactable collection records are immutable reusable Definitions;
registry entries are exact declared live Instances with their own Definition reference, Location,
enabled/visible state, quantity, Trait deltas, and Property state. Room Interactable occurrences refer
to those exact registry identities rather than defining another live-object record family.

Room, Character, and Interactable Gameplay Instances may attach compatible Traits and carry declared
typed Property assignments. Scene, Dialogue, Verb, Interaction, and Map are immutable program or
vocabulary definitions and are not Property/Trait owners. Universal same-type gameplay `extends` is
retired. Categories, tags, record colors/order, notes, graph positions, selections, preview state, and
workbench state remain editor-only.

## Optional narrative traceability (#529)

Non-Asset full authoring records may carry `narrativeRefs: [event.some-event, ...]`
on their record wrapper. Scene program Events, Dialogue blocks, segments and
edges, and Interaction rules may independently carry the same optional field.
Each ID is a typed canonical Story catalog locator (`<story-type>.<kebab-case-slug>`);
values are arrays of strings and must use a supported Story record type.
An omitted list requires **no Story catalog** and does not change validation
or gameplay. The references are many-to-many: one Story Event may map to
several engine records/steps, and one engine element may map to several Story
requirements. Nested links retain the existing engine subrecord `id` as their
location anchor.

The link boundary checks **shape only** in the strict editor and generated
native authoring schemas. It deliberately does not assert that a Story path,
specific record, implemented narrative choice, or Scene mapping exists. The
separate `noveltea narrative validate/context/readiness/metrics` commands own Story
catalog semantics. Engine Scene *Event operations* remain execution steps,
not Story *Events*. Scene, Dialogue, Interaction, Room and Conditions keep
their existing gameplay authority; narrative locations and World Entities do
not imply mandatory bespoke Rooms, backgrounds or production assets.

Tracked YAML, standard editor save/reopen, `noveltea fmt`, and portable
Project export/import retain these optional fields. Both the native and
TypeScript compiler lowering explicitly construct gameplay wire data rather
than copying authoring-only references into the compiled runtime contract.
This is authoring implementation intent, not gameplay data, user authorization,
or a certificate of VN production feasibility. The read-only
`noveltea narrative coverage <story-root> --project <project-root>` command
indexes the saved engine-owned references by Story ID and reports unverified
claims, missing/duplicate links, and separate authored Test evidence without
promoting mapping metadata into gameplay authority. See
[the narrative CLI reference](../editor/NARRATIVE_CLI.md#native-story-to-project-implementation-coverage-530).

## Startup and Settings

Entrypoint is a strict Room, Scene, or Dialogue reference. The Project also names one Bootstrap Module by stable Script Module ID. Each fresh Project VM imports that module synchronously without gameplay-state authority; its initialization and any modules it explicitly imports must complete without yielding before the entrypoint starts. Typed settings include display/text,
system Layout roles, title behavior, default font, application icon, localization, and runtime
defaults. The canonical Project Inventory is the player Inventory; Project Settings authors its
starting contents by creating or relocating exact Interactable Instances into it, with quantity on
stackable Instances. Inventory settings may designate one default Inventory Layout; interaction
settings may designate one default Verb Menu Layout. These are presentation/default-selection settings
over the same exact Inventory and Interactable identities, not alternate gameplay state. Presentation settings include the validated project-default Room navigation transition;
an explicit navigation request and then the selected exit override take precedence over it.

Localization reserves the `noveltea.*` named Message namespace for engine-owned player text. Built-in
system Messages provide engine source text and available built-in translations without requiring
Project catalog duplication. A Project may override one of the defined system Messages; that source
and any target translations then use the same freshness, provenance, review, locale negotiation, and
runtime `MessageRealizer` path as Project Messages. Project-owned named Messages may not create new
keys in the reserved namespace.

## Compilation

`compileAuthoringProject` is the sole semantic compiler. It validates schemas, Traits and Property
requirements, references, programs, resources, settings, and startup; lowers specialized
Room/Scene/Dialogue/Interaction content; removes tooling metadata; and emits deterministic canonical
gameplay bytes. Interactable Definitions and declared Interactable Instances remain separate compiled
records, with exact Instance Location/quantity/state preserved and no retired Item Definition/Item
Stack lowering path.

`publishCompiledArtifact` is the shared gameplay publication module. The deep
`prepareRuntimeArtifact` module is the sole preparation interface used by preview, playback,
Runtime Package export, and platform/CLI export; it assembles file entries, shader/material metadata,
diagnostics, source identity, and package options around those exact bytes.

## Native Runtime

The native decoder validates and links untrusted compiled gameplay into immutable
`CompiledProject`. The running-game loader combines it with final package manifests/resources,
certifies Lua, and constructs one `runtime::RunningGame` containing one `runtime::RuntimeSession`.

Mutable values live only in typed `SessionState` and feature/flow state. JSON is not retained as
runtime truth. Unsupported authoring, compiled, or package schemas fail with structured diagnostics;
there is no legacy import/runtime fallback.

## Editor Commands

Ordinary fields and source are file-first. Editor saves operate on logical save units and exact file
revisions; external source changes reconcile against the saved baseline without silent overwrite.
Project/entity structural mutations use the shared command/graph/transaction infrastructure so dirty
state, undo/redo, diagnostics, reference rewrites, and filesystem changes remain coherent. The public
`noveltea` CLI uses the same workspace and transaction services for headless create/rename/delete and
usages operations.

Key implementation areas:

```text
editor/src/shared/project-schema/authoring-project.ts
tools/project_authoring/semantic_graph.cpp
tools/project_authoring/native_compiled_project.cpp
tools/project_authoring/native_runtime_artifact.cpp
tools/project_authoring/native_runtime_physical.cpp
tools/editor_tool/native_working_runtime_artifacts.cpp
tools/editor_tool/native_cli.cpp
editor/src/renderer/project/project-store.ts
editor/src/renderer/project/entity-operations.ts
engine/include/noveltea/core/compiled_project.hpp
engine/include/noveltea/runtime/running_game.hpp
engine/include/noveltea/runtime/runtime_session.hpp
```

The collection relationship matrix is documented in
[`DOMAIN_COLLECTIONS_AND_RELATIONSHIPS.md`](../architecture/DOMAIN_COLLECTIONS_AND_RELATIONSHIPS.md).
