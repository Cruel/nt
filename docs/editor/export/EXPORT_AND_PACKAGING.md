# Export and Packaging

Hotspot closure, built-in material resources, derived-mask treatment, and fixture materialization are
specified in `docs/architecture/HOTSPOT_AUTHORING_INTERACTION_AND_RUNTIME.md`.

## One Gameplay Producer

The editor has one gameplay producer:

```text
Current AuthoringProject
  -> publishCompiledArtifact
  -> canonical noveltea.compiled.project v1 gameplay JSON
```

`prepareRuntimeArtifact` is the single host-neutral preparation interface used by Play, test
playback, `.ntpkg`, platform export, and the CLI. It returns `prepared`, `blocked`, or `cancelled`;
only `prepared` carries a current `noveltea.prepared-runtime-artifact` version-1 value. The module
does not lower gameplay fields. Preparation first obtains the compiler's validated value without
serializing an intermediate Compiled Project. When the intent permits shader effects, it discovers,
compiles, and verifies those outputs before assembling the package once. Localization partitioning,
Material interface reconciliation, package planning, and source fingerprinting belong to that final
assembly; canonical gameplay serialization validates the finalized value. Public compiled-artifact
publication still returns canonical bytes for callers that consume them. Preparation does not build a
provisional package merely to determine whether compilation succeeded. Compiler linking checks target
existence through the graph module's reference-integrity-only traversal; editor graph indexes,
localization workflow data, and compiler symbol tables are not required for this check or lowering.

It attaches package file entries,
per-entry storage policy, required-seekable audio paths, display/platform options, shader/material
metadata, required shader binaries, normalized diagnostics, and a content/recovery source fingerprint
at their separate boundaries.

The result distinguishes compiled-artifact availability from diagnostics outside the
`runtime-package` boundary. Platform-only application identity, locale, signing, or deployment
errors do not suppress the compiled artifact or block Play/`.ntpkg`; platform export composes those
additional layers separately.

The deleted `buildAuthoringRuntimeExport`, `authoring-runtime-export.ts`, and
`runtime-project.ts` are not compatibility APIs.

## Downstream native tool transport

`editor/src/main/services/native-runtime-tool-service.ts` owns compiled-runtime Test
invocation, Runtime Package publication, and media-tool invocation. It does not read,
validate, normalize, or prepare a Project. Package diagnostic classification remains
post-publication presentation, not another admission gate. Native editor IPC and export
callers establish the appropriate working/clean-disk authority before invoking these tools. Shader compilation remains in `native-shader-compiler-service.ts`.

The pre-cutover `editor-tool-service.ts` contains only the legacy Project Open,
validation, Test catalog, and Project-to-Test preparation routes. It is a retirement
target, not an import surface for retained runtime tools. This separation does not
switch ordinary editor or CLI Project ownership; that remains the atomic #521 boundary.

## Export Profiles

The editor exposes one Export workbench tab. Its left sidebar pins the built-in Runtime Package
entry above alphanumerically sorted project profiles. Portable export configuration lives in the
top-level `/export` project subtree: `/export/runtime` is the built-in Runtime Package policy and
`/export/profiles` contains platform target recipes. `/export/assetMemoryPolicies` contains named
reusable memory policies managed from Project Settings. `/settings` remains reserved for ordinary
Project Settings data.
Profile creation chooses name and platform first, then enters the same target-specific editor used by
`Edit Profile`. Platform identity is immutable after creation. The currently selected profile, output
directory, installed-template build token, and signing identity are user-local execution state rather
than committed profile data. These choices persist automatically in
`~/.noveltea/config.json` under user export preferences, keyed by project ID and profile ID
(or a `project-path:` key for a Project without a durable ID). Current-only readers discard old
bare path-keyed entries; opening Export never migrates them. A moved Project with a durable ID
retains its selections. Two local checkouts with the same authored Project ID share these
preferences, so their destination selections must be managed accordingly. Output destinations
are passed as separate native export arguments. The historical `/export/runtime/outputPath`
project field is deprecated and accepts only the empty placeholder; new fixtures omit it.
An output directory must never be stored in that tracked field.
Edits to the portable Runtime Package policy, platform export profiles, and named Project asset
memory policies automatically persist through their exact native Project Save units after a short
debounce. Unsaved authoring records and other unrelated configuration units remain untouched; invalid
or externally conflicted edits retain recovery state and surface a save failure. Runtime Package
preparation continues to use clean native Project sources, so export can begin once that scoped
autosave finishes without a separate manual project Save. The Export page retains its last coherent
assessment while a native patch and scoped settings Save complete; it refreshes readiness once after
persistence rather than remounting the form on each native revision. The acknowledged
Project remains authoritative for policy/profile controls after Undo, Redo, and external
reconciliation; only an in-flight control edit uses temporary optimistic state. Profile and
destination selections remain stable independently of this synchronization. Concurrently superseded read-only
assessments are retried without a transient IPC error. The ordinary autosave interval is not presented
as a dirty Export tab; blocked or failed changes remain visibly unsaved.
Each authored platform profile owns `playerVariant: standard | devtools`
when an explicit variant is selected. Standard players use `buildFlavor: release` and no developer
instrumentation; optimized devtools players also use `buildFlavor: release` but compile the debug
frontend and instrumentation. Android's `buildFlavor: debug` remains a distinct packaging/signing
mode, not an alias for a devtools player. A profile's variant selects the eligible template family;
its exact installed build version remains a user-local choice.

Runtime Package is not an editable platform profile. Package-level behavior common to every export
lives on the normal Export pane. Every Runtime Package and platform profile owns an explicit
localization policy: a non-empty subset of Project locales marked Supported, an export default locale
inside that subset, and a Development, Release, or Reviewed release quality level. The Export pane
edits that policy directly and shows the prepared source-fallback counts separately from the
player-selectable locale list. New platform profiles initially include all currently Supported
locales and use the Project default locale.

Normal exports exclude unused assets and strip shader source by engine policy. Developer Mode exposes
only the exceptional overrides `Exclude Unused Assets` and `Include Shader Sources`; checksums,
shader compilation, shader-variant closure, and other package mechanics remain automatic.

Localization closure is part of `prepareRuntimeArtifact`, so Runtime Package and every platform
export consume the same prepared contract. Preparation emits only the selected locale definitions,
clears runtime parent-locale dependencies, and materializes each selected Message catalog with its
effective inherited or source-fallback realization. Runtime-package assembly then keeps only the
Source/export-default startup catalog in `game` and serializes the other selected catalogs as compact
`localization/<locale>.json` entries referenced by each compiled locale's `catalogPath`. The detached
package rebinds its compiled `sourceLocale` to the export default; explicit localized Asset realization
therefore also applies at that package source locale. Localized Asset mappings are flattened through
the same selected-locale closure; only selected variants, required source realizations, and
selected-locale font-stack assets are forced into normal package payload. Native package validation
checks detached catalogs one at a time against the source contract without retaining every language;
runtime locale switching demand-loads only the candidate catalog and returns residency to Source plus
active locale after commit. Native package validation permits an authored base media file
to be absent only when every selectable packaged locale resolves that logical Asset to another
physical realization. When every selected realization is complete, authoring-source Message/media
payload may disappear entirely. `Use source intentionally`
retains only that realization and does not make the authoring source locale player-selectable.
Missing selected content retains only the source fallback closure actually required and records its
Message/Asset counts on the Prepared Runtime Artifact.

Translation validation consumes source Message contracts without computing workflow freshness or
attention fingerprints. Export quality checks still derive those fingerprints when assessing
Current/Outdated and review state. Managed Lua lowering reuses source enumeration and analysis within
its operation; it does not retain identity-based analysis across mutable Project generations.

Localization quality findings are warnings rather than Compiled Project invalidity. Development
reports missing selected content, Release additionally reports outdated translations/variants, and
Reviewed release additionally reports content still marked Needs review. The editor requires an
interactive confirmation before exporting through those warnings. Headless Runtime Package and
platform export refuse to continue unless `--allow-localization-warnings` is supplied; that override
acknowledges only localization quality warnings and does not bypass technical export blockers.

Each platform profile selects a built-in Low/Balanced/High asset-memory policy or references one
named Project policy by stable ID, and may declare optional `video` encoding overrides (`quality`
and/or `maxResolution`) that apply after Project `settings.video` defaults and Video Asset
`data.videoEncoding` overrides during distribution preparation. Platforms with identical effective
video recipes reuse the same verified content-addressed `.noveltea/build/prepared-media/` outputs
across repeated exports and sessions, while changing one platform's override regenerates only that
target. Named policies are edited only in Project Settings; the Export
editor shows the selected policy's base and concrete values resolved for the profile target and can
navigate to the canonical policy editor. Those resolved values include independent absolute Warm
prepared-CPU, GPU, and audio ceilings in addition to total residency and temporary-preparation
ceilings. Platform staging receives the named policy definitions only to resolve the selected
reference, then writes the fully concrete limits into deployment/player metadata. Legacy percentage
authoring is converted at Project load, before this boundary; runtime admission receives only absolute
Warm ceilings. Authoring policy IDs never cross into the runtime contract.

Runtime-package compiler errors block package and platform export. Diagnostics retain compiler
codes, source paths, JSON pointers, owner paths, explicit boundaries, and deterministic ordering.
The complete producer and boundary inventory is maintained in
`docs/editor/project/PROJECT_VALIDATION_DIAGNOSTIC_MATRIX.md`.

Generated runtime metadata uses `[Unnamed Project]` and `0.0.0` when authored name/version values
cannot be used. These fallbacks exist only in the detached compiled artifact, manifest preview, and
package options; authoring content and recovery overlays are unchanged.

## Assets and Shaders

Runtime asset inclusion is audited from the authoring dependency graph. By default an authored asset
is retained when the graph has any runtime-relevant incoming usage, including conservative possible
source/Lua references; assets with no such usage are removed from both compiled gameplay resources
and package file entries. This is deliberately project-wide rather than entrypoint reachability: an
asset referenced by an otherwise unreachable Room is retained. Record-level tree shaking is not
performed. The same graph plumbing can support more aggressive record closure later without changing
the export contract.

Authoring asset metadata supplies source filesystem paths only after the asset survives that audit.
Shader/material assembly produces `shader-materials.json` and enumerates required platform binaries. The assembly is current-contract-only: role-owned pipeline state and renderer-owned sampler sources are derived from the canonical Material contract registry, while retired authored Material blend/scope fields and renderer source aliases are rejected before export. Normal runtime packages strip authored shader source while retaining all required binaries and metadata; Developer Mode/CLI can explicitly preserve shader sources for diagnostic exports.

Every authored audio entry is exported with explicit `stored` ZIP policy and included in the
required-seekable list. This is semantic rather than path- or extension-based: an asset at
`assets/audio/theme.wav`, FLAC, M4A, or another arbitrary path may be used later as music, ambience,
or voice and therefore must remain directly seekable. The native writer rejects the package if any
required-seekable entry is absent or compressed.

Shader compilation performed for package publication is side-effect-free. Its outputs are applied
to detached export metadata and required-binary lists; package export does not execute
`shader.applyCompiledOutputs`, mutate the authoritative project, dirty a save unit, or change the
readiness fingerprint captured from authoring content and recovery state.

These manifests do not get merged into gameplay JSON.

## Native Package Boundary

The editor invokes the native package writer with:

- canonical compiled gameplay JSON;
- package kind/name/version/creator;
- explicit file entries;
- explicit per-entry ZIP storage and required-seekable paths;
- display and platform launch metadata;
- optional shader/material metadata and required binaries;
- checksum/source-stripping options.

The writer has no project import, legacy game parsing, entity editing, or `ProjectDocument`
overload. The editor native tool remains responsible for package writing, shader compilation, and
typed playback/UI-test execution only.

For the standalone daemon CLI, Runtime Package publication is disposable-heavy work. The Project
owner reconciles and pins one portable resident generation, then the one-job worker prepares/writes
the package to a sibling staging path. External Asset bytes remain file-backed; their expected native
file identity, size, exact mtime, and captured content hash travel with the pinned snapshot. The
native Project owner proves its generation again after hashing binary Assets. The worker verifies
those expectations before publication, including when size and timestamp have not changed. Input
drift, cancellation, package failure, or worker failure must never publish the
staged file as the requested output. Final replacement is recorded as a recoverable output transaction
covering the staged package, previous-output backup, final path, and accepted state before any rename
can make the old package unavailable. Both the staging file and transaction record are registered with
the native broker. If the disposable process exits during backup or activation, broker cleanup reads
the transaction and restores the previous complete package; if acceptance was already recorded, it
keeps the new package and removes obsolete backup/staging debris. Recovery therefore does not depend
on the worker reaching a JavaScript `catch`/`finally`, and published final paths themselves are never
registered as disposable files.

Editable portable Project export (`project export`, `.ntproject`) is distinct from Runtime Package
publication. A disposable worker uses the owner-pinned Project generation for authored sources and
captures binary Asset hashes at the same authority boundary. The portable exporter reads its exact
live source files into a staged archive, checks captured source revisions and pinned binary Asset
identities/hashes before publishing, and refuses changed inputs without creating the requested
bundle. Cancellation is monitored through snapshot hydration and checked before the final atomic
move; its public interruption exit category is `130` rather than a successful export.

## Platform Export

Platform export resolves template compatibility using the required features derived by native
Compiled Project validation. The check includes nested Composition attachments and applies to
both automatically resolved templates and explicitly selected templates. The dialog's template
list can use the editable Project for an early hint. Final admission uses the exact compiled
artifact being exported.

The public headless entrypoint is `noveltea platform export`. `noveltea package export` remains the
Runtime Package (`.ntpkg`) command and is not an alias for platform publication. Electron has no
headless export, template-install, or low-level staging arguments; the editor UI and CLI invoke the
same orchestration and template-registry services through their respective host adapters.

Platform publication requires an explicit output path. It refuses every planned artifact collision
unless replacement is acknowledged, refuses symlink publication paths even when replacement is
acknowledged, and publishes through temporary/backup paths so failure or cancellation preserves the
previous complete output. Template replacement and removal similarly require explicit force. A
locally sourced template requires per-export acknowledgement in both the editor and CLI.

Normal standalone `platform export` uses the same generation-pinned disposable-heavy scheduler as
Runtime Package publication. Existing platform staging remains the publication boundary; after all
package/platform artifacts are prepared and verified but before any staged artifact replaces its
final destination, the CLI re-verifies the pinned external Asset identities/metadata. The live
Project owner may advance while this work runs. `platform export --check` remains a write-free
owner-short preflight. The accepted-export identity stored under `.noveltea/editor/` is
machine/editor-local execution metadata rather than authored Project state.

The isolated native lifecycle candidate (#517, enabled only by the native CLI
certification switch until #506) uses `platform-export-preparation` to capture the
complete native Project generation, exact authored source revisions, shader
overlays, and runtime Asset references. It passes that admission to the same
Prepared Runtime Artifact builder and platform orchestration service; no second
Project source reader, platform compiler, or platform publisher is introduced.
The non-publishing `--check` path uses the same selected profile, template,
signing, trust, collision, localization and identity decisions, without shader
compilation, package writing, or artifact activation. A cold CLI invocation
reproves the native source generation, while a disposable daemon worker uses
its already-pinned native and physical Asset evidence, including immediately
before activation. Accepted identity metadata is written to its dedicated
ignored sidecar, without replacing editor-owned recovery/draft state. An
editor-local change during publication can be detected and reported without
overwriting the editor state document.
Native Runtime Package reachability excludes platform-assembly-only App icon
and launch-image references, which the platform exporter processes separately.
This keeps the native package input inventory aligned with the existing
Runtime Package compiler and avoids including platform-only icon bytes in
`.ntpkg`.

The complete planned platform artifact set is activated through one recoverable publication record.
That record covers the output directory plus every applicable archive, symbols archive, AppImage,
DMG, and signing report, including deliberate removal of an obsolete artifact when the new export no
longer produces it. Previous outputs are backed up before activation; acceptance is recorded only
after the entire set is in place. Disposable-worker termination before acceptance causes broker
recovery to restore the previous complete set, while termination after acceptance retains the new set
and removes transaction debris. A partially renamed mixture is therefore never treated as a completed
platform export.

The direct-native Windows staging candidate independently reads back the published directory and ZIP
inventory, checks packaged bytes against staged inputs, and repeats the pinned Project generation,
physical Asset, application icon, and verified-template proofs before committing its publication
journal. SIGINT/SIGTERM cancellation checkpoints fail with exit status 130 while preserving the
previous output. Native journal recovery first validates *all* members of a multi-artifact
transaction before moving any of them: a missing prior backup with uncertain final-artifact
provenance, a symlink, or a missing accepted artifact leaves the journal and remaining evidence for
manual intervention instead of reporting recovery success. `platform export --check` inspects this
journal without mutating output. These guarantees qualify direct-native Windows and Web publication
on Linux. Target-specific Linux, macOS, and Android exporters and host-native Windows/macOS release
testing remain separate certification work.

Native Web export reuses the same admitted Project, verified template, physical Asset proof,
localization gate, `essl-300` runtime preparation, and transactional directory-plus-ZIP publisher.
The player template supplies `player.js`, `player.wasm`, and `player.data` and must declare the
profile's matching `web-threads` or `web-single-threaded` feature. The exporter emits content-hashed
download names (including `game.ntpkg`), a browser launch/resize shell, sized Web icons, PWA
`manifest.webmanifest`, optional versioned offline service worker, `DEPLOYMENT.md` with hosting and
cross-origin-isolation requirements, `player.json`, and `export-manifest.json`. The published directory
and ZIP are read back before acceptance. `--check` performs the same admission and compatibility
checks without writing files or recovering any previous publication journal.

The release workflow certifies native Web exports using actual player template archives rather than
only the existing TypeScript exporter: threaded/single-threaded players are exported for both `/` and
`/nested/game/` using `tests/native_cli/web_release_smoke.py`, their ZIPs and manifests are checked,
and the `pnpm web:certify-export` Chromium harness must observe the native player's ready marker,
runtime-package fetch, and loaded license notices. The editor and public CLI now use the same
native platform publication service.

The direct-native publisher reserves a persistent sibling `.noveltea-publication.lock` with an
exclusive OS-level file lock across recovery, staging, and journal acceptance. Other exporters and
recoverers must obtain the same lock; an active publisher cannot be mistaken for an abandoned
transaction. Output ancestors are checked for symlinks before any recovery mutation. Rollback intent
is journaled durably before a backup is consumed, making recovery restartable after interruption of
rollback itself. The private transaction journal has a strict current-build shape but **no independent
`formatVersion`**. Windows publication also transactionally retires an old `-symbols.zip` when symbols
are no longer requested. The persistent lock inode must not be unlinked while an export may be live.

Read-only `--check` performs in-memory native compilation/localization evaluation and requires explicit
acknowledgement for release localization warnings without creating runtime or output artifacts. Local
export configuration is strictly validated; the standalone native CLI now loads the same shared
`~/.noveltea/config.json` signing profiles and toolchain settings as the editor/native C++ CLI.
An explicit `--config` overrides that user state; `--signing-profile <id>` resolves exactly one
named matching-target signer, and bare `--sign` requires exactly one matching signer. Unknown,
missing, and ambiguous signers have `platform.signing_profile_required` diagnostics rather than
generic unsupported errors. The `templateRoots` field is parsed but does not override the installed
template registry, matching the existing TypeScript headless CLI. Configured toolchain fields are
retained for target-specific exporters; an unrelated Android/JDK toolchain setting must not prevent
unsigned Windows/Web preflight. Native Windows export now executes its configured signing and
independent verification commands using an argv-only host subprocess (no shell interpolation),
expanding `{subject}`, `{executable}`, and `{stage}` placeholders. Signable DLLs are processed
before the EXE, after PE resources have been finalized. Signed hashes are tracked in the
distribution manifest and separate `SIGNING_REPORT.json`, with complete archive/publication
readback and rollback on failure. A failed verification never replaces a previous output.
macOS and Android signing remain owned by #567/#568 and fail explicitly until implemented.
The common native staging boundary now receives the entire validated
`PlatformResolvedExportSettings` (toolchains, target-keyed signer configuration and signing intent),
not just an implicit unsigned choice. Target exporters use the resolved options without rereading
machine/user settings. Unknown or incomplete signing configuration fails closed. The Windows
`timestamped` report field is `true` only when the configured verifier is SignTool with `/tw`,
successfully verifies each signed file, and emits no warning; other verifier commands report
`null` rather than claiming unproven timestamp evidence. Signed release certification still
requires a trusted signing identity and timestamp authority; synthetic signer tests are not
evidence of an Authenticode-trusted release.
The native CLI stores successful-export identity
in the ignored `.noveltea/editor/platform-export-identity.json` sidecar instead of replacing the
editor-owned `state.json` (which contains live recovery and draft data). On editor Open, the latest
completed export identity is overlaid onto editor-local state; this avoids a read/rename race that
could otherwise overwrite concurrent editor recovery updates.

`platform export` produces the normal packaged artifact by default. Reusable signing configurations
are machine-level NovelTea user settings shared by the editor and CLI, not project-profile fields.
The editor selects a compatible signing identity in the Export pane and remembers that selection
locally per profile. The CLI uses `--signing-profile <id>` (which implies signing), or bare `--sign`
when exactly one signing configuration exists for the selected target. Results report whether
signing was requested and applied. Store publication is not supported.

When automatic template resolution finds more than one compatible installation it fails with the
exact `<template-id>@<build-id>` choices; no lexical or inferred-version winner is selected. The
editor shows a template selector only when there is a real choice, and when no compatible template
exists it offers Download and Install actions in place. Editor Settings has a separate installed
Template manager with Install/Delete only. It groups installed templates by platform and displays
archive validation failures from the shared installer inline; a failed install does not refresh or
modify the installed list. Delete remains confirmation-gated. The editor and CLI share
`~/.noveltea/templates`.

Export profiles do not expose capabilities. NovelTea derives the fixed requirements consumed by
template compatibility and platform packaging: external-URL launching is required where supported,
and Android additionally requires vibration/haptics. Network access, clipboard, gamepad,
microphone, notifications, custom URL schemes, and billing are not requested. External-URL support
does not grant Android INTERNET permission because navigation is delegated to the system browser.

`platform export --check` performs a no-write preflight and never compiles shaders, creates caches,
writes output, changes the registry, or updates successful-export identity. A completed publication
records application ID and save namespace in ignored project editor state; a later identity change
requires explicit acknowledgement.

The editor composes platform readiness from four explicit groups: current runtime-package readiness,
common application identity, selected-target metadata, and template/toolchain/signing environment.
Only the selected Desktop, Web, or Android target contributes target-specific diagnostics. Blockers
retain their stable code, canonical path, owner paths, severity, and boundary metadata so the Export
surface can navigate directly to project settings, the selected profile, editor-wide
Toolchains/Signing settings, template selection, or output controls.

The renderer requests export readiness for the active native Project revision and selected profile.
The retained native validation worker reuses its semantic compilation and assembles a read-only
runtime assessment using the native profile, localization and resource closure rules. Only compact
manifest counts, localization closure, source fingerprint and diagnostics cross IPC; neither the
Project nor a Prepared Runtime Artifact is sent to main for export.

Actual Runtime Package and platform exports require clean, saved sources. Main reconciles native
source observations, checks the session and revision, and invokes the native saved-project export
service with the selected destination, profile and explicit acknowledgements. The service owns
compilation, resource and shader verification, packaging, template resolution, signing and
transactional publication. It requests authorization from the live editor session at the publication
boundary and rechecks physical source proofs before activation. The editor refuses stale or dirty
generations; the native transaction preserves previous output on a rejected publication.

The editor transport is private; standalone CLI commands and package formats are unchanged.
Platform check-only requests use the native check-only path. The renderer retains only UI
orchestration, readiness presentation and synchronization of the live editor's identity display.
The native publisher records the successful identity in the exported Project's dedicated
sidecar, including the effective Android application ID; the renderer must not update another
Project after a session handoff. Identity and localization acknowledgements remain independent.

The saved export service reuses a native artifact only when the compiler identity, exact
saved-source generation, complete projected runtime profile (including localization, shader
variants and resource closure), and physical package pins match. The canonical runtime cache
remains independent of the editor's single retained noncanonical platform generation. A
read-only check may consume matching evidence but never creates or replaces it. A cache miss
uses the generation-pinned native compiler and physical preparation. Cache publication is best-effort:
a rejected cache write is reported in native export progress without changing the actual export
verdict. Cache source proofs recognize equivalent Windows short-name and canonical Project paths
without accepting linked files or directories below the Project root. Spatial template feature
resolution consumes that same invocation's compiled wire (or a compatible saved artifact),
rather than invoking an independent compiler. Working Play leases are
not accepted as saved-export authority. A private cooperative cancellation marker is checked
at compilation, preparation and publication checkpoints on every host, including Windows.

The previous TypeScript staging implementation is isolated under
`editor/src/test-support/legacy-platform-export/` solely for existing independent V3
release-certification witnesses. Production bundle closure rejects that directory; there is
no editor or CLI fallback to it.

Templates may carry a precompiled player or a platform build project. Desktop and Web templates
normally carry precompiled players. Template installation verifies the descriptor and file byte
inventory; target file modes come from that verified descriptor rather than host extraction
permissions. Desktop/Web installation also checks the named `licenses/index.json` catalog
and every license text against the SBOM and the template's declared files/dependencies.
The engine notices stay as individual files under `licenses/` in published exports,
not an aggregate text document. Their final ZIP/TAR publication is assembled by the editor/CLI without CMake or another
build toolchain, honors the profile compression policy, and writes those target modes into archive
metadata so cross-host publication does not depend on the host filesystem preserving POSIX
permissions. Android uses the source-template form: it carries a Gradle
project and structured Android descriptor while retaining precompiled native player libraries.
Project-wide Distribution Notices and the notices attached to included physical
Assets (including localized variants) remain separate files inside `game.ntpkg`;
they are not duplicated beside the game package in desktop/web exports.
Engine and Project notice catalogs each have a 512-entry limit; Project preparation
rejects an oversized catalog before creating a Runtime Package. The Licenses viewer
can display both valid catalogs together without applying a shared 512-entry cap.
The built-in **Licenses** menu lists verified engine/player notices under
**Engine & Libraries** and Project notice entries under **Game Assets**. Android
exports install the engine collection as player-readable assets, and final APK/AAB
inspection checks its complete contents against the template before publication.
The native canonical desktop/Web export evidence runner (`scripts/native-canonical-export-evidence.mjs`)
opens each finalized export's **actual system notice directory** and shipped `game.ntpkg`
with the installed native UI Test runner's production AssetManager and built-in RmlUi
Licenses document. The fail-closed witness selects every catalog entry and compares
the complete RmlUi text node with the hash-verified physical bytes. It checks exact
engine/Project index membership, the shared-font/Project-wide/localized notice fixture,
deduplication, public-versus-runtime engine copy equality, and corrupt/missing/malformed/
unindexed notice rejection. The Release canonical evidence gate rejects native exports
without this witness. This is **native host RmlUi qualification against finalized files**;
it is not a claim that the target Web/Android player actually opened its menu.
Android final player/device interaction remains a separate qualification.
Web release certification additionally launches the finalized browser player and requires
`player_pre.js` to fetch each indexed engine notice and its index from the distribution's
actual URLs, independently verify the downloaded bytes, and mount the exact notice inventory
into Emscripten's system filesystem. The browser verifier requires a player-side successful
staging signal and hashes the mounted bytes after initialization. HTTP traffic is supporting
evidence only: PWA worker precaching may duplicate requests or serve responses from cache.
Certification checks this behavior at root and nested base paths. This supplements,
but does not replace, an end-to-end browser-rendered Licenses-viewer interaction witness;
that target-player acceptance remains tracked by #418. See the scoped evidence and
platform limitations in `docs/runtime/certifications/PLATFORM_LICENSE_VIEWER_CERTIFICATION.md`.
The exporter runs its declared build workflow with an already installed compatible toolchain; it
never installs SDKs or silently builds NovelTea itself.

Android player templates are prebuilt native distribution inputs. Template production builds the
ABI-specific native player once, then stores the resulting shared-library closure and system assets
in the template archive. Project export does not require the NovelTea source tree,
CMake, the Android NDK, or a C/C++ compiler. Template installation uses the host archive utility,
and Gradle only merges generated game inputs and resources, packages the prebuilt libraries, and
signs the requested APK or AAB. Release CI records a narrow `llvm-readelf` certification artifact
showing that the template libraries retain at least 16 KiB `PT_LOAD` alignment. Per-project release
qualification verifies APK/AAB bootstrap/package integrity, native-library and ABI closure,
ZIP alignment, manifest data, signing policy, and pinned-bundletool handling where applicable.
Actual arm64 device install/launch is a separate `Android arm64 16 KiB certification` workflow and
is not claimed by the ordinary release platform report unless that device workflow itself ran.

Changing the effective application ID or save namespace after a previous successful platform export
shows a warning and requires an explicit confirmation before staging. Cancellation performs no
publication. Only complete target success records
`editor.lastSuccessfulPlatformExportIdentity`; failure, cancellation, partial publication, or a
metadata write conflict retains the prior identity. This metadata-only flush never marks project
content dirty.

Platform export has no compatibility content command for successful-export identity. The durable
record is written directly through the conflict-checked editor-metadata channel after final target
success.

Progress uses the `compiling-project` stage before packaging. Cancellation and structured
diagnostics remain part of the platform export contract.

## Package Layout and Loading

See `docs/runtime/PACKAGE_EXPORT.md` for the final ZIP/manifest contract and native validation.
Unsupported gameplay or manifest schemas fail; no fallback loader exists.

## Verification

Run editor formatting, typecheck, checks, tests, renderer/electron builds, project compiler
parity/goldens, runtime-package and Desktop/Web/Android export suites, and packaged-editor smoke.
Native changes also require Linux/Web builds and tests; use Android verification when the SDK is
available and packaged-platform behavior changes.
