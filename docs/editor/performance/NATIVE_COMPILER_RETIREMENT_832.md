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

## Integrated native editor lifecycle and comparative Debug measurements

Rebuilt the native CLI, engine worker and Node addon in the same worktree using
the standard `linux-debug` preset with `NOVELTEA_BUILD_AUTHORING_NODE_ADDON=ON`.
The five actual editor/backend and transport suites passed 75/75 in 274.52 s,
including the admitted saved/dirty Play and Test, clean export, source drift,
diagnostics publication, revision eligibility, crash/recovery and worker replacement
witnesses. The expanded real-editor runtime equivalence test also passed on its own
(4.85 s). It now demands native prediction for the acknowledged saved and dirty
generations, verifies that validation without demand does not return prediction,
and checks that a Test-only edit preserves prediction and the gameplay artifact
identity while acquiring an independent lease. The worker CTests
`native_cli_cache_writer_editor_interop` (6.53 s) and
`native_cli_working_validation_worker` (11.05 s) both passed with the real addon
and executable, covering native source proofs, cancellation, targeted stage reuse,
saved/working isolation, catalog-only edits, and generation recovery.
Typechecking passed after these additions. This does not yet count the optional
actual browser/WASM launch witness as passed.

The benchmark now accepts an optional final warm-sample count, defaulting to
one for historical invocations. Every ordinary incremental operation asserts
an acknowledged base and zero complete Project preparation/serialization;
compatible warm requests additionally assert zero semantic compilations.
Repeat invocations of warm Play and prediction use the same retained generation.

Measured on the same lawdeep host (Ryzen 7 5700G, 16 logical CPUs, Linux
6.1.0-35-amd64, Node 24.16.0, standard Debug), with other verification work
overlapping some samples. Native build source: `e775b7cff349370c493f4882985f706d1b75f81e`.
CLI SHA-256: `3afd065bac0fc0e0e0b5e5db8f4007fe0f674ed11b8c2355ee04d32d0c4cdc9f`;
addon SHA-256: `33bd926217e50f148265352b6ca76338de3c69d263d459a764e985b94d7180db`.
The exact original workload generator is retained (50 paragraph repeats,
original Feature Lab locale and formatting inputs), not a substitute sparse
markup or fewer-locale fixture. Run each independently to preserve RSS meaning:

```sh
export NOVELTEA_AUTHORING_PROFILE=1
node editor/scripts/benchmark-native-working-validation-transport.mjs \
  build/linux-debug/tools/editor_tool/native-cli/noveltea \
  build/linux-debug/tools/project_authoring/noveltea-authoring-node.node \
  tests/projects/feature-lab feature-lab prediction 50 10
# Repeat for 500-10m and 5000-10m, with final sample count 5.
```

Warm results are median [minimum, maximum] in milliseconds; cold, edit, repair,
and Save are individual samples, not distributions. The original baseline
large-Project sequences were incomplete; no numerical speedup against those
uncompleted baselines is inferred.

| State | Feature Lab, 310 YAML records | 500 records, 10,019,232 added text bytes | 5,000 records, 10,863,088 added text bytes |
| --- | ---: | ---: | ---: |
| Open | 2,010.97 | 5,410.68 | 22,417.72 |
| Cold saved | 12,164.35 | 30,588.12 | 84,755.46 |
| Warm saved | 32.12 [30.93, 46.81] | 52.26 [49.76, 62.39] | 153.87 [143.83, 191.18] |
| Warm saved prediction | 53.64 [52.84, 56.72] | 150.68 [146.43, 157.06] | 1,058.19 [921.01, 1,094.91] |
| Single text patch (synchronous addon) | 2,244.66 | 4,158.12 | 22,299.90 |
| Dirty validation | 1,731.44 | 16,784.92 | 36,837.25 |
| Warm dirty | 34.47 [32.08, 38.11] | 43.92 [40.23, 45.02] | 182.73 [178.58, 266.74] |
| Warm dirty prediction | 55.91 [53.25, 59.14] | 154.61 [140.92, 162.93] | 1,065.33 [993.66, 1,213.76] |
| Invalid reference (Stage 1) | 336.06 | 80.63 | 77.88 |
| Repair validation | 374.60 | 129.88 | 441.51 |
| Scoped Save | 276.60 | 339.32 | 545.66 |
| Equivalent post-Save validation | 102.08 | 128.97 | 542.39 |
| Peak addon RSS (bytes) | 207,282,176 | 572,059,648 | 1,054,437,376 |
| Peak worker RSS (bytes) | 179,879,936 | 1,295,736,832 | 1,702,203,392 |

| Transport and work | Feature Lab | 500 records | 5,000 records |
| --- | ---: | ---: | ---: |
| Initial domain transfer bytes | 1,512,234 | 12,118,396 | 18,358,902 |
| Single text edit request bytes | 3,717 | 95,977 | 2,167 |
| Warm validation request bytes | 332 | 332 | 332 |
| Warm saved validation response bytes | 745 | 745 | 746 |
| Warm dirty validation response bytes | 745 | 746 | 747 |
| Warm prediction request bytes | 368 | 368 | 368 |
| Warm saved prediction response bytes | 371,910 | 1,613,442 | 10,286,816 |
| Full domain transfers after initial admission | 0 | 0 | 0 |
| Warm compatible gameplay compilations | 0 | 0 | 0 |
| Max incremental native projection bytes hashed | 49,108 | 94,806 | 48,447 |
| Complete Project preparations/serialized bytes in incremental projection calls | 0 / 0 | 0 / 0 | 0 / 0 |

The per-call addon profile independently confirms zero complete preparations,
physical projections, and complete serialized bytes on incremental projection
calls; source-proof hashing remains permitted. Cold/dirty compilation counts
were 1/1 in each workload; warm, repair and equivalent Save were zero.
Feature Lab warm validation/prediction distributions fall within the #829
provisional budgets (prediction worker medians 42.11/44.01 ms), and the
text-patch sample improves on #828's 4,840.64 ms. Neither these Debug patch
measurements nor the worker latency establish actual renderer input-to-paint
latency. The 5,000-record prediction is a deliberately requested derived
projection, not a compiled gameplay/prepared artifact, but its 10.3 MB response
and roughly one-second cost are significant. Cold admission and editing
latency for large text-heavy Projects are still expensive; the large-workload
baseline gaps cannot be represented as performance passes.

The actual editor candidate IPC tests also passed (2/2, 54.38 s) after
correcting the old single-Test assertion to require `report.passed: true`.
The historical allowance for missing prepared video is no longer accepted
as successful Test evidence. The Electron/Xvfb lifecycle smoke passed with
the assembled editor and the source-matched Debug addon/CLI. Its first launch
failed because the worktree lacked Electron's executable distribution; the
retry reused the host's matching Electron 43.1.1 distribution, not another
checkout's editor bundle. This smoke covers rendering, authenticated IPC,
validation, live working-file observation/import, and project creation/open;
it is not a browser/WASM Play launch or input-to-paint timing measurement.
Formatting and TypeScript typechecking passed for the final changes.

### Optimized native certification

The standard `linux-authoring-release` preset was built from the same native
source with testing, the tests manifest feature and the authoring addon enabled.
CLI SHA-256: `7fd0e1297659cf40fe4c0f9c0c827b4e69f4fcfdb32bb8a902ca893bcb30b2b6`;
addon SHA-256: `d96f94327c56b0cfd3c94f1298b3d52d53d73b1b07b69e03d05bace4babc346f`.
All five selected CTests passed (62.54 s total): cache-writer/editor interop
(2.06 s), working validation worker (2.26 s), semantic prediction (14.19 s),
compiled Project certification (26.62 s), and runtime artifact certification
(17.41 s). These are optimized correctness witnesses, not optimized latency
or complete platform qualification.

## Outstanding V2 work

The original 50 MB workload remains to be measured. Optimized comparative
timings and actual editor responsiveness measurements are still outstanding;
the Debug latency distributions above do not establish the latter. Run the
source-matched browser/WASM Play witness, applicable web/platform and remaining
required tier checks, and complete the comparative certification against
the #828 baseline and #829 budgets. See `NATIVE_SEMANTIC_RETENTION_BUDGET_829.md`
for the baseline limitations and existing budgets. No schema or protocol
versions changed in this slice.

### Maintainer-approved follow-up ownership (2026-12-15)

The native cutover remains the V2 integration owner. The residual internal
authoring latency/scaling work and unmet corresponding measured latency budgets
are transferred to #838, following native JSON library consolidation (#837).
Neither follow-up blocks #817/#832 closure once retained acceptance is met.
This is not a performance pass: #832 still measures and evaluates the established
budgets on the original four workloads, reports failures and missing evidence,
certifies the structural transfer/cache gates, and verifies actual editor
responsiveness (including absence of cutover-induced material regression).

The earlier 5,000-record Debug text-patch sample (22.30 s) included #834,
but not #835. Its native profile counted three Project snapshot assemblies
(17.84 s aggregate), one full semantic graph assembly with 5,000 record
contributions, one editor record contribution check and only 2,167 bytes
transferred downstream. The addon response serialization was approximately
8.6 KB. The precise resident-graph fallback cause and exclusive CPU cost of
JSON parsing versus copying, traversal and other processing remain open;
do not infer Release or renderer input latency from that sample. #838 owns
remediation, while #837 owns library consolidation and its own compatibility
and performance evidence. See the revised #817/#832 issue acceptance criteria.

### Post-#835 optimized large-workload sample

Merged `origin/master` (through `e2d7c7cfa`, including #835) in
`8a6a805aa` and rebuilt the standard `linux-authoring-release` CLI, addon and
engine worker. The initial CMake regeneration required the existing explicit
`NOVELTEA_CLI` host-tool environment setting; the corrected build passed.
CLI SHA-256 `d3bbc4cb0a115bb350f3c88784a439a33f376dfa7e88fc42ecd9706377769572`,
addon SHA-256 `a19bb2d304d30eb0ccf5139be3fcaf9091a1e720dff130d9738e2a9fb60765c6`.
Same original 5,000-record workload (10,863,088 text bytes), five warm repeats;
full sequence passed. Raw logs: `build/linux-debug/reports/issue-832/`
`post-835-release-5000-10m.{jsonl,profile}`. Timings in milliseconds:

| State | Release (post-#835) |
| --- | ---: |
| Open | 3,121.94 |
| Cold saved | 11,109.19 |
| Warm saved | 65.70 [61.72, 70.69] |
| Warm saved prediction | 417.96 [387.39, 468.70] |
| Single Dialogue text patch | 3,385.24 |
| Dirty validation | 5,251.29 |
| Warm dirty | 75.22 [71.10, 81.70] |
| Warm dirty prediction | 442.32 [375.95, 466.91] |
| Invalid speaker patch / repair patch | 2,324.98 / 2,478.01 |
| Repair validation | 98.56 |
| Scoped Save | 96.83 |
| Equivalent post-Save validation | 108.93 |
| Peak addon / worker RSS (bytes) | 1,014,800,384 / 1,637,584,896 |

The benchmark structural assertions passed. The text-patch profile still
counts three Project snapshot assemblies (2.424 s aggregate), one full graph
assembly, 5,000 graph contributions, one editor record contribution check,
and an 8,645-byte addon result. These demonstrate that the underlying scaling
issue persists in optimized builds and is owned by #838. The preceding Debug
sample is not a matched A/B isolation of #835; neither result measures actual
renderer input latency. The other optimized workloads and actual browser/WASM
and editor responsiveness witnesses are covered by the subsequent final
certification below.

### Final optimized workload and runtime evidence

Same post-#835 Release binaries, host and benchmark script as above. Five
warm repetitions; cold, patch, repair and Save are single observations.
Timings in milliseconds (warm values are medians):

| State | Feature Lab | 500 records / 10 MB | 5,000 records / 10 MB | 500 records / 50 MB sparse |
| --- | ---: | ---: | ---: | ---: |
| Open | 220.82 | 777.11 | 3,121.94 | 2,556.70 |
| Cold saved | 1,411.37 | 3,569.09 | 11,109.19 | 5,473.48 |
| Warm saved | 8.20 | 12.63 | 65.70 | 9.46 |
| Warm saved prediction | 13.21 | 41.77 | 417.96 | 20.00 |
| Single text patch | 265.17 | 688.41 | 3,385.24 | 1,669.00 |
| Dirty validation | 190.72 | 1,920.63 | 5,251.29 | 698.43 |
| Warm dirty | 11.09 | 15.04 | 75.22 | 11.73 |
| Warm dirty prediction | 14.98 | 47.15 | 442.32 | 22.47 |
| Invalid speaker patch | 57.32 | 432.25 | 2,324.98 | 1,190.87 |
| Repair patch | 58.92 | 429.18 | 2,478.01 | 1,202.67 |
| Repair validation | 63.17 | 24.53 | 98.56 | 25.09 |
| Scoped Save | 74.32 | 89.87 | 96.83 | 95.11 |
| Equivalent post-Save validation | 14.94 | 25.08 | 108.93 | 21.57 |
| Peak addon RSS (bytes) | 182,489,088 | 516,435,968 | 1,014,800,384 | 1,433,423,872 |
| Peak worker RSS (bytes) | 117,129,216 | 1,231,020,032 | 1,637,584,896 | 802,631,680 |
| Initial worker request bytes | 1,512,234 | 12,118,396 | 18,358,902 | 51,761,232 |
| Ordinary text-edit request bytes | 3,717 | 95,977 | 2,167 | 2,167 |

The original dense 5,000-record/50 MB fixture (50,934,873 added text
bytes) still fails admission: `contract.limit` (native certification
traversal limit), 6,561 diagnostics, zero worker transfer. Open took
5,146.90 ms and rejected admission took 6,330.47 ms. No limit was raised.
The existing separately named single-locale sparse-markup workload adds
50,013,402 text bytes and completes the whole sequence, including an initial
transfer exceeding 32 MiB. This proves large valid transport, not successful
admission of the original dense fixture. All completed workloads satisfy
the structural projection, transfer, retention and warm compilation checks.
Feature Lab is inside the #829 provisional warm budgets; #828 did not
establish valid large-project latency thresholds. Release and historical
Debug results are not a matched build-mode A/B. The remaining expensive
patch/dirty operations and scaling are #838's responsibility.

Feature Lab Play (same Release binaries): cold 2,574.20 ms; warm median
9.91 ms; first pseudo-locale 237.59 ms; warm pseudo-locale median 8.68 ms;
manifest name patch 143.60 ms; dirty Play 394.87 ms; equivalent Save Play
21.05 ms. Peak addon/worker RSS 174,891,008 / 170,094,592 bytes. Initial
transfer 1,512,304 bytes, dirty update 40,031 bytes; warm descriptor 5,307
bytes. Pseudo-locale generated no shader compilation or FFmpeg calls and
hit the existing media cache. Dirty Play compiled once and reused media
and shaders; equivalent Save reused the artifact without semantic or
physical preparation. The complete raw logs are `post-835-release-*.jsonl`
and corresponding `.profile` in the report directory above.

### Web runtime and final authority audit

Built source-matched `web-editor-preview` with the Release host CLI and
Emscripten; export inventory passed (18 exports). WASM SHA-256
`39d7f7ac636a7456139d71f800eb354600f4d3380a38b6d4934d03448de768d7`.
The actual Chromium/SwiftShader witness (`NOVELTEA_PLAY_WASM_WITNESS=1`,
`native-editor-runtime-equivalence.test.ts`) passed. Independent saved and
dirty instances loaded the compiled Project and verified native artifact
resource bytes against manifest hashes in WASM FS. The editor CI job now
explicitly runs this witness using the downloaded source-matched preview.
Raw logs: `post-835-web-preview.log`, `post-835-wasm-play.log`.

Removed the unused TypeScript opaque-video preparation IPC and production
encoder/tracer path. The editor retains only authorized video source timing
inspection, distinct from runtime preparation. Independent media encoder
and decoder qualification helpers remain test-only; source and production
closure prohibit them from becoming a second runtime authority. Native
physical preparation supplies actual opaque/alpha runtime artifacts. Typecheck,
renderer/Electron builds, production closure, bundle policy and 69 media/IPC
tests passed (two optional tests skipped). See `post-835-media-ipc.log`
and `post-835-editor-build.log`. No schema or protocol version changes.

### Actual Electron editing and Save

Ran the assembled Electron renderer through Xvfb and Chrome DevTools input
events on a copied Feature Lab with the Release addon and native worker.
The witness caught a real Save/reconciliation defect: sparse manifest YAML
replaced the normalized renderer `bootstrapModule` reference, causing the
settings editor to crash. The projection now consumes native normalized
working and baseline manifest values, as it already does for records; a
regression test covers shorthand references and omitted settings defaults.
The repaired real editor witness passed. Native validation follows current
revision acknowledgments rather than treating a superseded request as a
valid result. Both samples typed 18 characters and saved the exact text.

| Input measure (ms) | Idle | Runtime preparation outstanding |
| --- | ---: | ---: |
| Input-to-next-frame-after-React-commit p50 | 2.83 | 10.76 |
| Input-to-next-frame-after-React-commit p95/max | 9.67 | 12.05 |
| Coalesced flush-to-native-ack (one sample) | 123.82 | 121.15 |
| Real input events overlapping preparation | 0 | 17 |

The concurrent preparation was correctly rejected as superseded by the
newer edit; Save persisted both exact strings. This is an actual renderer
paint-readiness proxy, not a physical display/input latency measurement.
There is no matched #828 pre-cutover renderer frame distribution, so the
within-run idle comparison demonstrates responsive editing under load but
does not establish a statistical pre/post regression bound. Absolute
internal authoring patch/validation scaling remains assigned to #838.
Raw witness: `post-835-editor-responsiveness-fixed.log`; prior failed probe
logs are retained, including the actual renderer exception before repair.

### Final regression disposition

After relinking the source-matched Release certification executable, all six
selected native CTests passed (32.17 s elapsed): compiled Project, runtime
artifact, semantic prediction, physical preparation, working validation
worker and cache-writer/editor interop. The final editor regression run
passed 161 tests across eight files, including real session/candidate IPC,
worker, graph, manifest projection, scoped Save and Project Settings.
Source/bundle closure, workflow tests and editor typecheck passed. Earlier
Debug and optimized witnesses remain recorded above; the final renderer
fix does not change native binaries or their ABI. Final logs are
`post-835-final-native-regression.log` and `post-835-final-editor-regression.log`.

Local certification covers native Linux and the actual Web/WASM preview;
separate web-debug and Windows/macOS/Android release qualification were
not rerun locally. Reuse the earlier platform contract/fixture evidence
and leave platform execution and release qualification to the existing CI
and V3 owners. The original dense 50 MB rejection and missing historical
matched renderer distribution are explicit limitations, not performance
passes; the valid sparse 50 MB transport and current interactive witness
provide the available representative integration evidence.
