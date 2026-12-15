# Native compiler retirement and V2 certification (#832)

This is the in-progress V2 evidence ledger for #817. Production editor
validation, prediction, Play, authored Test and export use the retained native
owner. The former TypeScript semantic compiler, artifact preparation, and
legacy platform staging implementations have been physically removed.

## Production closure

- Focused controller commands use `composition-input-wire.ts` for the small
  typed input projection; this is not a Project compiler.
- The export dialog reads the authored material collection to present UI
  controls. Its readiness and export results remain native-owned.
- The candidate source-graph test includes main, preload, renderer and the
  native authoring worker. It rejects the old compiler lowering, prediction
  compiler, artifact preparation and legacy platform-export implementations.
- The emitted production provenance guard rejects the same compiler modules
  in bundled chunks. The renderer and Electron builds passed this guard
  across all five production output roots.

## Initial Linux Debug evidence

Base `16858a224`, lawdeep, isolated worktree, standard `linux-debug` preset,
Node 24.16.0 (the workspace requests 24.18.0). The native CLI and
`noveltea-runtime-cache-publish-certify` were rebuilt. Editor typecheck,
80 focused editor tests and all 16 closure guard tests passed. The aggregate
editor build was blocked by pre-existing control-coverage inventory failures
in the Model/Character editors; the renderer and Electron bundles built
independently and passed production closure.

`native_semantic_prediction` passed (112.92 s, Debug), including the focused
#829 evidence for inline icons, prediction groups and Engine3D material
resource/Save Contract behavior. This does not certify #805's independent
performance gate. `native_runtime_physical` was skipped because the pinned
FFmpeg 9.0.1 media tool was unavailable.

The compiler corpus now supports a transitional `--native-only` mode that
compiles independently with reversed input object ordering, preserves ordered
arrays, and exercises the existing native decoder, admission, staged-family,
execution and pinned Save Contract assertions without invoking the TypeScript
compiler. The focused `ordering,missing-entrypoint` cases passed, including
the unconditional speaking/model/physical glTF drift witnesses. The full
native-only corpus also passed 11 complete-wire cases and nine invalid-input
rejections, including Feature Lab runtime execution, prediction hints,
extended locales and source drift (about 183 s elapsed). The original
differential registrations were retained until the replacement corpus passed.

## Native-only certification cutover

The artifact corpus passed in native-only mode after correcting the repeat
assembly request to include admitted Material inputs. It checks native
decoding, canonical JSON, package metadata and file inventory consistency,
repeat assembly, locale quality warnings, and rejected source paths. The
physical test passed in 49.42 s with the pinned FFmpeg 9.0.1 executable from
the existing native CLI installation, supplied through `NOVELTEA_FFMPEG`.
This supersedes the earlier missing-tool skip.

The two differential CTest registrations and TypeScript reference scripts
were removed and replaced by `native_compiled_project_certification` and
`native_runtime_artifact_certification`. The unused TypeScript runtime
build cache and Test catalog implementations were physically deleted;
the native catalog contract remains unchanged. Editor typechecking and
16 closure tests passed after that deletion. The renamed CTest registrations
passed independently (165.35 s compiler, 111.16 s artifact, Debug).

The TypeScript Test playback projection was removed after its audio,
player-loop/scoped-choice and spatial pre-action assertions were migrated to
the native Test catalog certification executable. The native catalog test
and all 11 editor authored-Test schema tests passed. The editor retains
only the readiness contract for this projection; playback lowering belongs
to `native_cli_test_catalog.cpp`. The schema inventory names the native
producer without changing any contract version. The renderer and Electron
bundles were rebuilt and passed closure after the removal. The Linux Debug
`format-check` and `cxx-policy` targets passed, including JSON boundaries,
schema inventory, module boundaries and dependency checks.

## Editor fixture migration and localization closure

41 editor fixture cases now use the native compiler certification executable
for compilation, shared lowering, Save Contract hashing, condition/command
lowering and Message IDs. CTest supplies the executable explicitly; independent
editor-only runs skip these native-dependent cases instead of invoking the
retired compiler. The native Map fixture also compares compiled output before
and after normalization; the full Map suite passed 20/20. The permanent focused
Map registration avoids repeating the full semantic suite. Native-process tests
have a 30-second per-case timeout for Debug/loaded-host execution. Both final
CTest registrations passed (23.06 s compiler and 17.69 s focused Map). The
compiler suite has 134 passing tests and two independently gated preview tests
that remain skipped without their focused-preview executable.

The export dialog and platform readiness unit tests now consume bounded native
assessment fixtures rather than computing an assessment with TypeScript runtime
artifact preparation. The platform acceptance fixture uses native compilation.
The 35 focused export tests passed. These UI mocks are not end-to-end export
certification.

Managed Lua source tracking was separated from runtime localization lowering,
and the export localization diagnostic filter was separated from export
localization closure. The unused TypeScript focused-preview Lua realization
implementation was deleted. The source and emitted-bundle closure guards now
reject the old condition, Lua localization, Message and export localization
lowering modules. All 42 focused localization tests, all 16 closure guard tests,
editor typechecking and independently built renderer/Electron production closure
passed (Node 24.16.0; workspace requests 24.18.0).

## Physical compiler and preparation retirement

The compiler lowering modules, Flow Prediction compiler, TypeScript Save Contract
calculator, runtime artifact preparation and its Node/renderer adapters, export
localization closure, and legacy export orchestration have been physically deleted.
The renderer retains compiled-wire validation, editing and localization source
tracking, bounded native assessment/result types, and transport. The former full
prepared-runtime-artifact request is rejected at the IPC boundary. A source guard
now also checks physical absence, in addition to production import/bundle closure.

The migrated localization fixtures compile and assemble with the native executable:
Message ordering and identity, orphan handling, locale/voice selection, and RML
system Message IDs. Distribution-notice coverage exercises actual native artifact
preparation and package-file selection, with real source revision evidence. Media
tool resolution and shader absence tests exercise their surviving editor services.
The former mock export orchestration suite is superseded by native platform command
certification (including publication failure, stale source, cancellation, signing,
and archive verification), native cache publication, and the editor IPC/export
service tests. At this checkpoint the remaining platform staging fixtures still
supplied release CI smoke receipts, including real desktop launch evidence. The
following checkpoint replaces them with native release witnesses.

Post-deletion verification: 286 editor tests passed across 24 suites, with two
focused-preview tests skipped because their separate executable was not configured;
17 closure guard tests passed, editor typechecking and native formatting/policy
checks passed. Linux Debug CTest: native CLI platform commands 99.65 s, runtime
cache publication 5.97 s, expanded editor compiler fixtures 19.19 s (3/3 passed).
Fresh renderer and Electron production builds, emitted native production closure,
and bundle policy also passed. The host Node version remains 24.16.0 rather than
the requested 24.18.0. These are focused regression results, not the full V2
qualification.

## Platform staging and release witness retirement

All six legacy platform staging services, the duplicate Android artifact inspector,
the TypeScript deployment builder, and their producer-dependent tests have been
removed. The remaining capability display projection is UI-only. The old staging
request type is gone; the native export contract and receipt format versions are
unchanged. Source absence is now guarded for the entire former staging directory.
Release jobs use the existing native Linux, Windows, and macOS exporter scripts
to produce the required desktop smoke receipts. The Linux X11 and Wayland lanes
still require an actual portable and AppImage launch; Windows verifies the real
PE resources and running game; macOS verifies the bundle, direct player launch,
LaunchServices, DMG, and ad-hoc signing. The native Android report is the sole
accepted input to current release certification; historical reports are unchanged.

The replacement native command tests inspect archive bytes, Unicode paths,
declared modes and compression, generated Web icon dimensions, service-worker
notices, and the actual emitted Web surface-metrics function. The previously
missing `renderPerf` argument forwarding was restored in the native Web shell.
Android certification rejects altered, extra, missing, and absent notice inventories
without overwriting the prior artifact. The retired private icon-generation tests
also asserted legacy quality warnings and arbitrary native override paths. Those
are not current authored native export contract features; the deletion does not
introduce them or change current native diagnostic codes. See the diagnostic
matrix's cutover note. The canonical platform acceptance Project is the relevant
export fixture here; Feature Lab remains covered by the native compiler/artifact
and prediction suites above.

Linux Debug verification: all five native platform CTests passed (59.83 s total),
including Windows PE and macOS/Android staging fixture tests, not real host launches.
The launch witness's five independent fail-closed regressions passed. The six
focused editor suites passed 102/102, all 17 closure tests passed, editor typecheck,
native formatting/policy, renderer and Electron builds, emitted closure and bundle
policy passed. The 19 release promotion/workflow tests passed. No new schema or
protocol version was introduced. Node was 24.16.0 rather than the requested 24.18.0.

An initial local X11 smoke attempt against a Dec 5 release archive rejected the
new compiled Project at player startup (older decoder/schema), as the strengthened
launch witness requires; it earned no release receipt. The actual source-matched
Debug player was rebuilt, a local Debug template was generated with its current
runtime assets and dependency notices, and installation succeeded. The local
export preflight was cancelled to bound this verification run after over two
minutes; no local launch or receipt is claimed. Source-matched release templates
and host launch lanes remain V3 work, not certified by these Linux Debug fixture
tests. AppImage tooling and Weston were unavailable locally.

## Outstanding V2 work

Optimized compiler corpus certification; actual editor Play/Test/export integration and
lifecycle/failure witnesses; applicable web/platform runs; and comparative
performance certification against the #828 baseline and #829 budgets. Record
Feature Lab and the three representative text-heavy workload sizes, including
the structural counters, latency, memory and responsiveness measures from
#832. See `NATIVE_SEMANTIC_RETENTION_BUDGET_829.md` for the baseline limitations
and existing budgets. No schema or protocol versions changed in this slice.
