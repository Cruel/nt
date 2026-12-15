# Authoring Compiler

`compile_native_compiled_project` in `tools/project_authoring/native_compiled_project.cpp`
is the sole production Authoring Project to Compiled Project Format V1 compiler.
It consumes an already-admitted, normalized Project generation and, where applicable,
pinned source revisions and native-resolved Model and Material inputs. The saved CLI
and retained editor worker share native compilation and preparation; editor-only
parsing, field projections and transport do not own compiler semantics.

The former TypeScript compiler, Flow Prediction builder, Save Contract calculator,
and runtime artifact preparation/orchestration have been removed. Editor schema
validation and canonical wire serialization are not alternate compiler entrypoints.
The native fixture executable supplies compiler evidence to editor tests; the
source and emitted-bundle guards reject retired implementations.
Platform export likewise uses native deployment, icon generation, staging,
publication, and artifact inspection. The editor retains the bounded
export request/result contracts and capability display projection, not a second
platform exporter. Desktop release-smoke evidence comes from native CLI exports
and actual player launches.

The native runtime preparation and publication owner assembles the validated
compiled object and exact canonical gameplay JSON. Validation, prediction,
Play, authored Tests, and export demand the appropriate generation-pinned evidence.
The renderer receives diagnostics, bounded projections or artifact capabilities,
not a second compiler input/output round trip. Production consumers must not
independently lower or publish a compiled Project. Localized text
remains a semantic Message reference through compilation rather than being rendered into the current
locale. Project localization stores opaque stable Message identities, one Source locale, one Supported
Default locale, explicit locale metadata, sparse target translations, and sparse structured-owner
identity overrides for editor-mediated semantic refactors. Lowering deterministically sorts stable
Message IDs into dense package-local `MessageId` values and emits source/target Message
catalogs without publishing authoring UUIDs. Locale lowering also compiles NovelTea's vendored
Unicode-CLDR cardinal rule data into a compact rule program and captures locale number symbols,
grouping, digits, display names, direction, and font selection. Players therefore evaluate the same
compiled locale semantics without linking ICU or another localization runtime. The shared authoring
Message-resolution seam owns requested-locale parent traversal and Source-locale fallback for tooling
that needs a concrete value, including focused preview and dependency invalidation, so callers do not
duplicate realization policy.

The compiler always runs named stages: normalization, semantic validation, symbol linking, lowering,
resource collection, assembly, wire validation, and canonical serialization. During assembly it also
binds the complete runtime document to one deterministic `saveContract` identity. That identity is
derived only from state declarations and checkpoint-addressable executable structure: Property/Trait
and Inventory declarations, compiled gameplay definitions/programs, Bootstrap Module identity/source,
and referenced runtime resource identities. Project display metadata, localization text, runtime
settings, and asset/layout source details do not change the Save Contract by themselves. Diagnostics
use the closed `CompiledDiagnostic` shape with stable codes, source path, JSON pointer, deterministic
sort keys, and de-duplication. A compiled project and canonical JSON are published together only when
no error diagnostic exists.

## Native compiler stages

As part of the native authoring/CLI cutover, `tools/project_authoring/native_authoring_resources.cpp`,
`native_authoring_messages.cpp`, `native_authoring_shared.cpp`,
`native_authoring_programs.cpp`, and `native_authoring_dialogue_interaction.cpp`
now lower a **cold**, natively
admitted Project into nonpublishable compiler projections. The shared projection covers declared
Characters, Rooms, Interactable Definitions and Instances, Verbs, Interactions, Scenes and Dialogue
metadata, Maps, Archetype effective configurations, Traits, Properties, Inventories, Layouts,
Material interfaces, and runtime settings. It uses the same compiled Message-ID mapping as the
resource and localized-text lowering. Material interface resolution reads the build-embedded native
shader registry, not an independent runtime JSON catalog.
The subsequent native program projection attaches Room lifecycle and exit-rejection
Gameplay Commands (including effective Room Archetypes), ordered Scene Event instructions,
Scene terminal continuations and nested Gameplay Commands. It reuses the same normalized
Project and Message/Lua lowering, and resolves Material parameter types from the
already-lowered shared Material interfaces rather than independently interpreting presets.
The same Gameplay Command and Condition conversion is used by Dialogue/Interaction
programs. Dialogue lowering includes stage/media slots, cue ordering, branching
segments and edges, speaker identity, completion targets and numeric Message
references. Interaction lowering includes selectors, rules, nullable offers,
guards, Verb defaults and Project undefined behavior.

`tests/native_cli/compiled_project_certification.py` checks these projections on cold
native-admitted generations, including stable array ordering, nested declarations, inherited
defaults, typed references, and malformed-input rejection. It compares independent native
compilations with changed object insertion order and checks native decoder admission.
The test also substitutes the staged native programs into the complete wire and
independently decodes that candidate through the native runtime decoder.
The Feature Lab witness also exercises native-lowered Dialogue and Interaction
through the real runtime executor, including a global Property mutation.
The staged certification probe deliberately returns the structures under `native.shared`, **not** a
complete `CompiledProjectWire`. Locale runtime metadata, prediction, production
Save Contract, assembly and publication are separate stages. A
passing staged projection does not authorize a runtime-cache publication or package/export path.

The compiler builds complete collection and nested-ID symbol tables and runs a semantic link pass over
authored references. Before shared-definition lowering, declared Room, Character, and Interactable
records resolve their optional same-kind Archetype chain plus explicit instance overrides. Character
`initialWorldState` and Interactable `initialState` remain instance-local. Shared-definition lowering
then converts the resulting effective declared-instance configuration, identity, runtime settings,
localization, Property and Trait declarations, resources, Trait attachments, authored property assignments, and every non-program definition into `CompiledProjectSharedDraft`. Archetype records themselves are never emitted into the compiled-project wire.

Scene lowering extends that deterministic, non-publishable draft with every Scene instruction and
terminal continuation. Ordinary Scene gameplay mutation lowers through the shared Gameplay Command
compiler; Scene audiovisual/timeline orchestration and advanced gated Runtime World transactions
remain specialized Scene instructions. Room lowering keeps declarative `canEnter`/`canLeave` guards and emits the
canonical `scriptHooks` mappings used to seed the frozen Hook Registry; Room lifecycle handlers and
Compose are named Script Module exports rather than embedded effect programs or a standalone Compose
Script field. Scene comments and disabled steps are omitted; branches and choices may target only
retained executable instructions. Instruction-local Character pose/expression and Dialogue
start-block references are checked against their owning records.

Most Scene lowering remains one-to-one; the author-facing `set-variable` convenience Event is lowered
to the same compiled Gameplay Command batch used by explicit Scene mutation batches:

| Authoring step | Compiled instruction |
| --- | --- |
| `set-background` | `set-background` |
| `actor-cue` | `actor-cue` |
| `call-dialogue` | `call-dialogue` |
| `show-text` | `show-text` |
| `audio-cue` | `audio-cue` |
| `set-variable` | `gameplay-effect-batch` with one `set-global-property` command |
| `gameplay-effect-batch` | `gameplay-effect-batch` with shared Gameplay Commands |
| `run-lua` | `run-lua` |
| duration `wait` | `wait-duration` |
| input `wait` | `wait-input` |
| `conditional-branch` | `conditional-branch` |
| `choice` | `choice` with shared Gameplay Command effects |
| `set-layout` | `set-layout` |
| `transition` | `transition` |
| `comment` or a disabled step | omitted |

Specialized program lowering completes the draft. Dialogue remains a graph: Sequence, Choice, and
Redirect blocks; Line and RunLua segments; Next and Choice edges; stable IDs; conditions, shared Gameplay Command effects,
logging, show-once, safe-point, speaker, text, redirect, entry, and completion data lower directly.
Comment blocks and segments are omitted. Interaction rules retain stable IDs, named slot selector unions, pure Guards, explicit priorities, nullable Offers, and the same shared Gameplay Command vocabulary used by Dialogue and Scene mutation surfaces; authored list order is not a runtime resolver tie-break. Verb definitions retain named slots, locale-neutral `bindingOrder`, localized slot label/prompt and completed-command text, availability, and default program, but carry no Property assignments or Trait attachments. Runtime evaluates the selected Verb's local availability and resolves matching Interaction Rules by structural selector containment, Guard result, and priority. An empty unhandled result falls through to that Verb's default program, then the optional Project undefined-Interaction behavior, then the localized engine response.

Assembly also generates resident-action prediction slices from those already-lowered programs rather
than asking runtime prediction to traverse Interaction definitions. Each Interaction Rule, Verb
default, and optional Project undefined-Interaction program receives a semantic prediction point; its
program summary includes any terminal Scene, Dialogue, or Room handoff. Compiled Layouts receive
resident Layout points that carry their Layout dependency. These slices do not imply adjacency:
runtime admits them only from a Current-Room resident prediction root.

Gameplay Commands have authoritative stable authoring IDs matching the compiled contract.
The editor allocates collision-free IDs on creation and preserves them during editing and reordering;
validation rejects duplicates within each program.

Focused expected-output, malformed-input, and deterministic-order tests cover each draft boundary and
the native compiler. Resource closure and assembly retain every authored runtime resource in the
compiled tables because approved Lua APIs
may resolve stable IDs dynamically; the compiler also walks every typed Asset and Layout reference in
the assembled document and rejects an absent gameplay resource. Material references remain typed but
resolve through the separate authoritative shader/material manifest rather than being copied into
gameplay JSON.

The native compiler strictly validates and publishes the complete wire value and canonical
JSON together. Definition/resource tables are stable-ID sorted while authored semantic sequences stay
in authored order. The checked-in corpus under
`editor/src/renderer/test/fixtures/compiled-project-golden/` contains thirteen current-format decoder
inputs: minimal, the canonical exploration/fast-forward/linear/flow/Layout-signal/vocabulary cases,
comprehensive, Trait/property/localization, resources, Scene program, Dialogue program, and Interaction
program. The repository stores these JSON documents pretty-printed for useful review, diff, and blame;
tests parse each fixture and reserialize it through `serializeCompiledProjectWire` before comparing it
with the compiler's compact canonical bytes. The corpus therefore still detects canonical byte drift
without treating repository whitespace as part of the runtime contract. It covers every top-level
definition/declaration/resource family, all specialized program discriminants, typed resource
references, inline and asset-backed resource sources, every variable/property scalar type, Trait
attachment/configuration, and nested stable IDs. The former TypeScript golden generator is
retired; these checked-in decoder fixtures are not regenerated by a second compiler.

Tests also prove editor metadata and representative authoring collection insertion order cannot affect
bytes, and that metadata-only project changes leave `saveContract` stable while executable changes
change it deterministically. Preview, playback, package export, and CLI consume the published
canonical artifact; no runtime-project adapter remains.

## Standalone Project Compilation

A saved Project is admitted from its tracked workspace sources by the native
`noveltea` executable, without launching Electron. Use the public `noveltea validate`
and `noveltea package export` commands documented in [CLI](../editor/CLI.md).
The obsolete `pnpm project:compile` TypeScript entrypoint is not a supported
production command. The CLI documentation owns its current diagnostic,
argument and exit-code contract.

For developer-only cold complete-wire inspection and regression certification,
build `noveltea-runtime-cache-publish-certify` and use
`--emit-native-compiled` as described in the
[native compiler certification record](../runtime/certifications/NATIVE_COMPILED_PROJECT.md).

`editor/src/renderer/test/fixtures/project-compiler-cli/minimal-project/` is an existing
small, valid workspace-v1 fixture used by native cold Runtime Package export and focused
Project-session certifications. It intentionally includes several independently editable
record families, a physical Asset, Layout companion files, dependent and unrelated Rooms,
and a simple authored Test. Keep its original startup Room and bootstrap valid, but it
does **not** require a particular number of records.

The previous compiler golden-generation description is historical: the legacy generator
is no longer present. TypeScript golden projects under
`compiled-project-golden-projects.ts` are constructed independently; expanding this native
fixture does not regenerate them. Feature Lab remains the full-corpus acceptance fixture.
