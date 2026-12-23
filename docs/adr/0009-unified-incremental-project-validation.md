# Unified Incremental Project Validation Across Editor and CLI

Status: accepted (2026-12-09; implementation specification: #742; certification: #747).

## Decision

Eliminate the split between live semantic-only editor validation (`validateWorking`) and
disposable-copy explicit editor validation (`native-working-stage-validation.ts`) by running one
shared, overlay-aware C++ downstream validation pipeline for both CLI `validate` and the editor,
keeping unsaved working evidence strictly isolated from saved Project files, saved build outputs,
and saved validation caches:

1. **Stage 1 in `noveltea-authoring-node`, shared downstream pipeline in an editor-managed persistent `noveltea __editor-native` worker:**
   - `noveltea-authoring-node` remains the sole in-editor `ProjectSession` and Project-tree
     `SourceAuthority` owner, keeping downstream compilation off the interactive `patch()`
     mutation path and supplying Stage 1 semantic/localization diagnostics, working-aware
     source-location lookup, and per-domain input identities.
   - Downstream stages — extracted from the existing resident disk validation owner in
     `tooling_native_project_validation.cpp` — cover **Compiled Project / ActiveText**
     (`compile_native_compiled_project`, already resident-cached for CLI), **physical Drop Surface
     mask validation** (`native_project_drop_mask_diagnostics` in
     `tooling_native_project_asset.cpp`, keyed by admitted byte revisions), **portable sources**
     (overlay-aware for unsaved text/shader overlays and pending deletions), **distribution
     notices**, **font coverage**, and **Material/shader compilation + reflection** (updating
     `validated_material_compiler_effective` to honor `shader_overlays_` and adding overlay/deletion
     support to `ShaderCompileOptions` / `shader_compiler.cpp`). They execute in a persistent
     `noveltea __editor-native working-validation-worker` stdio worker scoped 1:1 to the open
     native Project session, preserving the existing EOF-based one-shot `__editor-native <op>`
     command untouched.
   - The worker never touches the CLI daemon broker (`tooling_daemon_broker`) and never acquires
     `native-clean-writer.lock`, allowing safe coexistence with any already-running CLI daemon and
     adding zero additional Project-tree watchers.

2. **Acknowledged-projection worker protocol, strict working write isolation, and Save publication ownership:**
   - Keep the working validation cache in memory for the open session, hydrating per-program shader
     and per-locale font ledgers on startup from `.noveltea/cache/authoring/native-clean-current.json`
     without persisting a second working-validation ledger.
   - **Acknowledged projection state (coalescing- and restart-safe):** The worker accepts an
     initial full snapshot over a versioned (`protocolVersion: 1`), 4-byte big-endian
     length-prefixed UTF-8 JSON stdio protocol (capped at 32 MiB request / 16 MiB response,
     fail-closed on overflow, with protocol writes sent on a `dup()`'d fd while OS fd 1 is
     permanently routed to `/dev/null` / `NUL` so `shaderc` stdout can never corrupt frames) and
     returns an `acknowledgedProjectionId`. Subsequent updates use whole-domain replace or
     `'unchanged'` computed strictly against the worker's last acknowledged projection (explicit
     domain digests for `completeProject`, `sourceRevisions`, `overlays`, and `deletions`), never
     against single-edit `validation_work()` deltas. A fresh/respawned worker or any base-identity
     mismatch replies `resync-required` and forces a full snapshot resync before incremental
     updates resume.
   - **Strict isolated write destinations for *all* working shader misses:** Untouched shader
     programs may reuse verified binaries from `.noveltea/build/` strictly **read-only** via exact
     SHA-256 and dependency proofs. **Every** shader compile miss during working validation —
     whether caused by dirty `shader_overlays_`, an empty saved cache on a clean Project, a
     tampered saved binary, or an unsaved Material-only edit — must write both compiled binaries
     and shader compiler cache manifests exclusively to isolated working roots under
     `.noveltea/cache/editor-working-shaders/` (never `.noveltea/build/` or `.noveltea/cache/`),
     using unique-temp atomic renames (`<target>.tmp.<pid>.<seq>`) for content-addressed outputs
     (bounded and reusable across restarts by SHA-256 + dependency proof) and RAII-cleaned
     per-compile staged source directories under `.noveltea/cache/editor-working-shaders/staging/`
     (with dead-PID/stale sweep on worker startup) to prevent concurrent or retiring-worker
     collisions.
   - **Sole saved-cache publisher & read-only hydration:** Public saved `noveltea validate` (and
     the CLI daemon's resident saved-validation owner under `native-clean-writer.lock`) remains
     the **only** publisher of `.noveltea/build/` shader binaries and full stage ledgers in
     `native-clean-current.json` (while `ProjectSession::maintain_clean_cache()` continues to own
     Stage 1 clean-cache publication only). Editor Save never instructs the working worker to
     write saved roots; saved shader publication happens on the next public saved validation,
     while unaffected warm in-memory working caches (fonts, untouched shaders, notices, Drop
     Surface masks) remain reusable across Save. On worker startup (including partially dirty
     startup), hydration reads `native-clean-current.json` strictly read-only and imports **only**
     the independently keyed `shaders` and `fonts` ledgers (never whole-Project `portable` /
     `notices` / `materials` projections), re-proving every reused entry against exact current
     inputs and falling back cleanly to an empty in-memory cache on stale or malformed ledgers.
   - **Effective lookup, read-set fencing, and deterministic negative caching:** Effective source
     resolution follows `active overlay -> pending deletion (absent) -> verified disk bytes ->
     absent`. During shader include resolution (`source.parent -> project/shaders ->
     engine_shader_root`), the compiler records both resolved dependencies and any **absent
     higher-priority project include candidates** so a newly created local include that shadows a
     fallback invalidates a previously cached valid program. Cache reuse and publication verify
     actual read sets and relevant path membership through `SourceAuthority` (including location
     lookup before publication). Only deterministic authored errors are cached; failing shader
     programs retain full shader-tree revision proofs (`all_shader_revisions`) so newly created,
     deleted, or replaced includes always invalidate them.
   - **Proven per-stage fast-skip boundaries:** Compiled Project / ActiveText fast-skip builds on
     the existing proven exclusion (top-level Room/Map `label`, guarded by empty cached compiled
     diagnostics unless separately proven with coordinate reprojection) and exact domain input
     digests; fields validated by the engine (such as Stage node transforms and Room descriptions)
     remain inputs to Compiled Project validation unless separately proven excluded, while
     harmless edits still skip unrelated stages (fonts, notices, portable sources, Drop Surface
     masks, shaders).

3. **Explicit stage eligibility, independent downstream execution, and CLI projection parity:**
   - Separate four concepts instead of overloading a single `valid` boolean:
     - **`semanticValid`**: Stage 1 structural/schema/semantic/localization admission (including
       invalid configured entrypoint target); gates all downstream stages when `false`.
     - **`compiledEligible`**: `semanticValid && entrypointConfigured`. An absent `/entrypoint`
       emits `COMPILER_ENTRYPOINT_REQUIRED` and skips **only** Compiled Project lowering while
       portable sources, distribution notices, Drop Surface masks, font coverage, and
       Material/shader validation still execute.
     - **`validationStatus`**: `pending | skipped-stage1 | complete | failed | superseded`.
     - **`diagnosticsSettled` vs. `actionReady`**: `diagnosticsSettled` is `true` for terminal
       `complete`, `skipped-stage1`, and `failed` states; **`actionReady`
       (`nativeProjectDiagnosticsReady()`) is strictly `true` ONLY when `validationStatus ===
       'complete'` for the active `(projectSessionId, workingRevision, projectionRevision)`**, and
       strictly `false` on `pending`, `skipped-stage1`, `failed`, and `superseded` so
       downstream-dependent actions (such as localization review) are never enabled when
       downstream validation was skipped.
   - Once `semanticValid` is `true`, portable sources, distribution notices, Drop Surface masks,
     font coverage, Compiled Project / ActiveText (when `compiledEligible`), and Material/shader
     compilation + reflection execute independently in **both** editor and CLI (removing CLI
     `portableFailure` early returns and restored-ledger short-circuits).
   - CLI preserves its public JSON envelope, compatibility projections (`WORKSPACE_MANIFEST_INVALID`,
     `WORKSPACE_SOURCE_READ`, `AUTHORING_HOTSPOT_AUTHORING_TARGET_NONE`, and omitted
     `authoring.interaction.selector-conditional`), and single-failure exit codes, with exact
     exit precedence **`70`** (operational / protocol / validation-unavailable / internal failure)
     > **`5`** (source conflict) > **`3`** (Stage 1 workspace manifest/record parse failure) >
     **`6`** (native tool/shader/font failure) > **`4`** (authoring, compiler, ActiveText,
     notice, Drop Surface mask, or downstream portable-source `WORKSPACE_SOURCE_READ` failure) >
     **`0`** (valid). This preserves portable-only exit `4`, malformed-record-only exit `3`, and
     unavailable exit `70` consistently across single- and mixed-failure runs.
     Editor and CLI parity compares canonical findings before presentation/compatibility
     projection, with known CLI projections explicitly asserted.
   - Preserve all five authority invariants established during the native validation cutover:
     never mutate saved files or saved caches from working validation; admit only
     native-acknowledged `ProjectSession` state; fence `(workingRevision, sourceRevisions)` before
     and after execution; keep heavy compilation off the mutation critical path; and report only
     canonical Project-relative paths.

4. **Two-phase coalesced scheduling, quiet pending honesty, Problems filtering, and fail-closed resilience:**
   - Stage 1 semantic + entrypoint diagnostics publish immediately on each acknowledged revision.
   - Downstream validation coalesces behind a short settle debounce (~250 ms) with at most **one
     in-flight request plus one latest-pending slot** (never queueing a backlog and never
     hard-killing healthy `shaderc` mid-compile, while applying a bounded 30 s per-request
     watchdog timeout with 1 s `SIGTERM`→`SIGKILL` escalation and deterministic EOF→`SIGTERM`
     (500 ms)→`SIGKILL` teardown awaited during Electron `before-quit` and Project close/switch).
     Concurrent physical disk changes reconcile through the native owner and retry once (for
     disjoint/clean edits against reconciled state, and for dirty-path conflicts against retained
     working bytes plus updated disk baseline/conflict notices); a second drift fails closed with
     a terminal conflict error. Worker crashes fail closed (`editor.native-validation.failed`) and
     lazily respawn on the next edit or explicit Validate with a full snapshot resync.
   - Progressive IPC carries `(projectSessionId, workingRevision, projectionRevision)` and fences
     completion and working-aware source-location reprojection against all three.
   - Explicit **Validate** flushes raw form drafts (`native-field-drafts.ts`) and debounced text
     sources before capturing the target revision, bypasses the settle debounce immediately, and
     resolves to a defined terminal outcome (`complete`, `skipped-stage1`, `superseded`, `failed`,
     or Project closed).
   - `nativeProjectDiagnosticsReady()` stays `false` until full validation completes for the
     active session, working revision, and projection, while UI chrome stays silent during typing
     and fast cache hits — showing a subtle *"Checking…"* indicator in the Problems toolbar only
     when downstream validation exceeds ~400 ms or during explicit Validate.
   - Editor live and explicit Validate publish identical canonical errors and warnings. The editor
     drops the legacy CLI alias `AUTHORING_HOTSPOT_AUTHORING_TARGET_NONE` (retained only in CLI's
     compatibility projection), keeps Problems toolbar filter controls visible even when empty or
     all findings are filtered out, defaults to **Errors + Warnings** (Info toggleable and
     persisted), and counts actionable Errors + Warnings on the Problems tab badge independently
     of active filters.

## Considered Options

- **Link downstream validation (`shaderc`, FreeType/HarfBuzz, compiler) directly into `noveltea-authoring-node`:**
  Rejected because `SuppressCompilerStdout` redirects process-global `stdout` (fd 1) via `dup2`
  around embedded `shaderc`, which is unsafe inside Electron's Node worker process; it would also
  bloat the `.node` addon across all three OSes and lose OS-level crash/memory isolation.
- **Route editor working validation through the global CLI daemon (`tooling_daemon_broker`):**
  Rejected to keep the editor decoupled from external daemon build-identity mismatches, broker
  idle/eviction lifecycles, certification runtime-root isolation, and queueing behind long CLI
  jobs. The CLI daemon and `ProjectSession` coordinate saved-cache writes via
  `native-clean-writer.lock` and atomic renames, while the editor working validation worker
  accesses `native-clean-current.json` and `.noveltea/build/` strictly read-only and never
  acquires `native-clean-writer.lock`.
- **Maintain a second full `ProjectSession` inside the validation worker:**
  Rejected to avoid doubling YAML parsing, resident memory, and Project-tree file watching on
  large (5,000-record) Projects.
- **Persist a separate working-validation cache ledger on disk:**
  Rejected because hydrating from `native-clean-current.json` plus a persistent
  `.noveltea/cache/editor-working-shaders/` scratch directory already captures cold-open reuse
  without adding locking, checkpoint-pinning, and GC complexity for a narrow mid-edit restart case.
- **Replace disposable `/tmp` copies with a persistent incremental shadow directory on disk:**
  Rejected due to file-sync/deletion/crash complexity and inability to reuse saved build/cache
  evidence cleanly without cross-contamination.
- **Allow the working worker to write `.noveltea/build/` on clean-Project misses:**
  Rejected because concurrent CLI daemon ownership and unsaved Material/overlay edits could race
  or contaminate disk-proven saved build outputs; keeping `.noveltea/build/` strictly read-only
  for working validation preserves a single saved-cache publisher.

## Consequences

- `validateNativeWorkingStages` (disposable full-Project copying for explicit editor Validate)
  will be retired once the resident worker lands, while `runNativeValidation` will be extracted
  into a dedicated saved-CLI validation helper so pre-admission **Project Candidate Repair**
  continues working before any native Project session is admitted.
- Permanent docs
  (`docs/editor/project/PROJECT_VALIDATION_DIAGNOSTIC_MATRIX.md`,
  `docs/editor/project/NATIVE_AUTHORING_WORKER.md`) will be updated alongside implementation.
- Removing downstream-to-downstream short-circuiting in the shared C++ pipeline applies to both
  editor and CLI, so existing CLI tests asserting that a notice/font/ActiveText error suppresses
  shader diagnostics will be updated intentionally as part of that slice.
- `noveltea validate --working` stays out of initial scope, but the overlay-aware downstream
  pipeline interface is designed so `validate --working` can drop its own temporary directory copy
  in a small follow-up.

## Certification (#747)

- `node editor/scripts/certify-native-unified-validation-parity.mjs` exercises automatic and explicit
  validation through the real main-process controller, native addon and persistent worker. Disposable
  Feature Lab and spatial fixtures are compared with independently saved CLI fixtures in direct,
  resident and warm-resident modes. Diagnostic comparisons include normalized source identity,
  coordinates, and the explicit public CLI compatibility projections. Authored sources, saved build
  outputs and the saved validation ledger remain byte-identical except for intentional Save or
  external mutations and the daemon's subsequent publication. Linux syscall tracing witnesses
  zero working-worker saved writer-lease acquisition attempts with a resident daemon active.
- `native_cli_working_validation_worker`, with work counters required, exercises unchanged and
  label-only reuse, spatial lowering, ActiveText errors and repair, physical mask invalidation,
  shader include errors, repair and higher-priority shadowing, and one-locale font invalidation.
  The controller-level parity cases also cover inverse/forward history patches, Save continuity,
  retained disk conflicts and Use Disk. Separate native shader-cache tests cover clean misses,
  Material-only changes and tampered saved binaries without publishing into saved build roots.
- `native_cli_daemon_idle_validation`, `native_cli_cache_writer_editor_interop` and
  `native_cli_portable_validation_cache` certify idle publication, read-only editor coexistence,
  external input invalidation and safe cache reuse. Saved downstream input projections carry their
  own exact source-generation proof rather than inheriting the semantic cache generation.
- Focused editor suites with the real CLI and addon include Project Candidate Repair, native
  session lifecycle and reconciliation, localization, diagnostics and Problems filtering.
  The Linux debug certification passed 117 focused native-backed editor tests, the default editor
  suite (2,723 passed, 278 environment-gated skips), and TypeScript typechecking. The native public
  CLI contract and daemon-owner tests passed with a bound compiler identity, including runtime
  package preparation with absent shader include candidates.
  The permanent [validation matrix](../editor/project/PROJECT_VALIDATION_DIAGNOSTIC_MATRIX.md)
  and [native worker documentation](../editor/project/NATIVE_AUTHORING_WORKER.md) describe the
  production validation path and reproducible certification entry point.

<!-- not-in-repo: native-working-stage-validation.ts -->
