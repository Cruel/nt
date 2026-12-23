# CompiledProject Wire

The format of `noveltea.compiled.project`, version 1: the game data that the compiler writes and the engine
reads. Read this before you change its shape. The steps are in
[record change routes](../engine/RECORD_CHANGE_ROUTE.md).

Three places describe one shape, and change together:

- `tools/project_authoring/native_compiled_project.cpp` is the only production writer.
- `engine/src/core/compiled_project_codec/` is the reader. It may check more, but must not accept a second
  shape.
- `editor/src/shared/project-schema/compiled-project.ts` is the strict schema that editor code and tests use.

The document contains immutable gameplay definitions (Characters, Rooms, Interactables, Verbs,
Interactions, Scenes, Dialogues, and Maps), Interactable Instances, Inventories, resolved Archetypes,
Traits, typed Properties, Stages, Compositions and Motion Tracks, typed runtime resources,
localization, runtime settings, one stable Bootstrap Module reference, one deterministic `saveContract`, and one Room/Scene/Dialogue entrypoint. `saveContract` uses canonical
`sc2:<32 lowercase hex digits>` spelling and is compiler-owned; native decoding validates and retains
it but never recomputes or repairs it. Cross-references, including references to Materials, are typed
discriminated references; generic collection/id references, authoring collection maps, legacy Object/Action names, comments, categories, tags, and
editor state are not legal fields.

Compiled localization contains `sourceLocale`, `defaultLocale`, an explicit locale inventory, and
Message catalogs. Each locale publishes `parentLocale`, `supported`, native and Project-facing display
names, text direction, its effective font stack, CLDR cardinal categories and a compact compiled
cardinal-rule program, locale number-format symbols/grouping/digits, and an optional package-local
`catalogPath`. Catalog entries carry a dense package-local unsigned `messageId`, target value, argument
contract, optional selector pattern, and localized Dialogue Cue placement as applicable. Dense IDs are
assigned deterministically from stable authoring Message identity; authoring UUIDs and named semantic
keys are not runtime wire identity. Compiled text that refers to localization uses
`{kind: "message", id}`; no other localized-text shape is accepted.

Ordinary compilation publishes the complete validated locale/catalog model for preview and tooling.
Runtime-package preparation may partition non-startup catalogs into `localization/<locale>.json`
entries and set the matching locale's `catalogPath`. The `game` document retains the Source catalog
and startup/default catalog only. Package loading validates detached catalogs against the Source
Message contract one at a time without retaining the complete multilingual working set. Runtime
locale preparation demand-loads a missing target catalog before semantic commit, and the committed
package retains only Source plus active catalog. Locale negotiation follows canonical BCP 47
truncation among Supported locales; Message fallback then uses the Source realization when the
selected catalog has no target entry.

The compiler may additionally publish a `flowPrediction` section containing immutable generated
optimization metadata. It is runtime-blind and non-authoritative: gameplay execution continues to
use the ordinary compiled Scene/Dialogue/Room definitions, while speculative loading may consume the
prediction metadata when present. The representation contains normalized semantic dependency groups,
Scene entry/step/terminal slices, Dialogue entry/execution/terminal slices, reusable Room lifecycle/presentation slices,
resident Interaction-rule, Verb-default, undefined-Interaction, and Layout slices,
typed control edges, semantic frontier markers, and compact compiler-lowered prediction command
summaries. Scene Stage dependencies live only on the Scene-entry slice; later Scene slices contain only
execution-local dependencies such as Asset, purpose-qualified Audio, Character presentation, Layout,
or Material references. Purpose-qualified Audio dependencies preserve the authored semantic audio
purpose so speculative loading can resolve the same typed request class as ordinary asset collection.
Dialogue entry slices introduce initial visible Stage/media dependencies once. Dialogue execution
slices then track the runtime block/segment/edge stage plus the cue/effect cursor so active prediction
can resume from the exact live `DialogueFramePosition` without replaying earlier cues or effects.
Dialogue line slices may introduce speaker/Stage/media Character presentation and purpose-qualified
voice/SFX dependencies; effect slices reuse the same narrow Gameplay Command summaries as other Flow
hosts. Choice presentation is a decision frontier whose enabled outcomes remain alternative control
edges rather than a fabricated selected branch.
Control metadata distinguishes sequential continuation, ordered Conditions, and Choices, while
frontiers distinguish ordinary progress from short waits, stronger waits, and player decisions.
Prediction command summaries admit only typed mutations, awaited/detached Flow handoffs, Conditions,
and explicit opacity markers needed by the predictor; they are not executable Gameplay Commands. Room
presentation remains represented semantically by Room identity rather than a duplicated asset
snapshot. Resident slices remain inert until runtime supplies a Current-Room resident root; merely
predicting prospective Room entry does not traverse them. Interaction and Verb resident slices
summarize their compiled programs, including terminal Flow handoffs, while resident Layout slices name
the Layout dependency directly. The index intentionally does not enumerate gameplay-state combinations. Absence of the
section disables this optimization without changing gameplay semantics.

The wire contains closed `SceneProgram`, `DialogueProgram`, `InteractionProgram`, and Room hook
representations. Program and nested IDs remain stable. Definition arrays are compiler-sorted by ID;
the compiler preserves the authored order of all semantically ordered arrays inside a definition.

The document is compact UTF-8 JSON without a BOM, with object keys in Unicode code point order and arrays in
their given order. Numbers are finite. `serializeCompiledProjectWire()` writes the same form in editor tests,
and turns negative zero into zero. Package manifests and shader/material metadata remain separate
documents.

Runtime settings publish the canonical reference resolution, project-wide world raster policy, and
independent UI/text accessibility policies. Aspect ratio and orientation are not compiled fields;
platform and bootstrap boundaries derive them from reference resolution only when required. Each
reference-resolution dimension is an integer from 1 through 10,000 across authoring, compiled wire,
package manifest, preview display, and player bootstrap validation.

Compiled image resources require `sampling: "linear"` or `sampling: "nearest"`. The authoring Asset
model may omit sampling as the semantic default, but every compiled-project and focused-preview
producer materializes that omission as explicit `linear` before crossing the wire boundary.
Non-image resources and focused-preview Shader binaries forbid the field. The TypeScript schema and
native decoders enforce the same discriminated shape; missing image sampling or sampling on another
resource kind rejects the complete compiled artifact or focused-preview candidate.

Every compiled Layout publishes a fully resolved UI/text scale policy. Scene `set-layout`
instructions and transition-group Layout mutations may additionally publish per-mount
`scaleOverrides`; omitted members mean no override. Native decode and execution retain those typed
overrides through mounted presentation policy.

Save-state load requires the persisted Save Contract to equal the compiled value exactly. A missing or
different contract is an ordinary load failure, never an input for migration or repair.

## Scene TransitionGroup wire contract

The only grouped transition instruction is `{ "kind": "transition-group", ... }` with a non-empty
`children` array, stable unique child IDs, `owner`, `transitionKind`, `durationMs`, `color`,
`waitForCompletion`, and `skippable`.

The children are closed to:

- `set-background` with typed asset/material references, Material overrides, color, and fit;
- `clear-background`;
- `actor-cue` with a typed Character reference and complete target placement;
- `set-layout` with `overlay` or `custom` slot and the literal resolved participation marker
  `plane: "world-overlay"`.

No child may contain waits, Flow changes, Lua execution, external requests, or another presentation
family. `cut` requires zero duration, no wait, and no color. `fade` and `dissolve` require positive
duration, and `dissolve` accepts no color. Native decode additionally links actor nested references and
requires a Layout child to resolve to `scene-overlay`, `room-overlay`, or `custom-overlay`.

This wire contract describes immutable compiled intent only. It contains no backend object, callback,
operation progress, or JSON-preserving runtime payload. Live runtime execution lowers the decoded
intent into committed desired targets, coherent presentation snapshots, and exact typed finite
operations without retaining the wire JSON.

Standalone `set-background`, `actor-cue`, and `set-layout` Scene instructions also carry required
`durationMs`, `waitForCompletion`, `skippable` and `transition` fields. `transition` is `none`, `fade` or
`cut` for a background, `none`, `fade` or `slide` for an actor, and `none` or `fade` for a Layout. Immediate forms require zero duration and no wait; animated
forms require positive duration. Actor `slide` is restricted to show, hide, and move. These fields are
compiled intent consumed by the live typed operation path; they never become backend-owned state.

## Decoding

`decode_compiled_project_json()` takes text and is the entry for the runtime and host.
`decode_compiled_project()` takes parsed JSON and is for codecs and tools. Both are in
`engine/src/core/compiled_project_codec/`:

1. The decoders check the schema, version and every field, and fill the plain structs in
   `engine/src/core/compiled_project_wire.hpp`. Unknown fields are refused.
2. `linker.cpp` turns them into definitions. It attaches Properties and Traits and reports missing ones.
3. `CompiledProject::create()` checks the finished model and builds its indexes. References between records,
   Scene programs and Map topology are checked in `engine/src/core/compiled_project_validation.cpp`.

`tests/core/compiled_project_wire_tests.cpp` covers all three steps, including missing references.

The result is one complete `CompiledProject` or `core::Diagnostics`, never part of a model. No JSON is kept.
Material references stay typed IDs until the package's Shader and Material metadata is checked.

## Shared samples

`editor/src/renderer/test/fixtures/compiled-project-golden/` holds sample documents that the TypeScript
schema tests and the native decoder tests both read. Together they cover the closed kinds of program,
instruction, condition and resource. They are indented only for review; runtime output is compact.

The program that once generated them is gone, so edit them by hand and run both sides:
`tests/core/compiled_project_wire_tests.cpp` and
`editor/src/renderer/test/compiled-project-wire.test.ts`.

`noveltea_fuzz_compiled_project_decoder` feeds these samples and malformed JSON through the same entry. A
parse failure must end in diagnostics, not an assertion or exception.
