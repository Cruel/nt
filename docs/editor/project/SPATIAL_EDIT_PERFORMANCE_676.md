# Spatial edit Release certification (#676 / #669)

## Configuration and reproduction

Measured December 3, 2026, on dev-lawdeep (Linux x64 6.1.0-35-amd64,
Ryzen 7 5700G, 16 logical CPUs, 134,392,356,864 bytes RAM, ext4 workspace,
Node 24.18.0, Electron 43.1.1 / Chromium 150.0.7871.114). The native
addon is Release, SHA-256
`a9f3e394385205705db06c16ce4bf8a59fde0b247fc639e6e73bf8a33858b6f9`.
The CLI SHA-256 is
`7449e069de063dbc545521734e630ac555c9b86bb27dc8bb655defe22e97d7c8`.
The source base was `889be5bda62e3e570b811743a113a9ca34037681`, with
the in-progress #676 changes. Package runs at 295 and 500 records preceded
the final Explorer/probe fix; the 5,000-record run used the subsequent
package `1.0.0-dev.889be5bda62e-linux-x64-889be5bda62e-20261203184122209`
(app.asar SHA-256
`d52355b80c8c8a2ce69c6d2ac83ef052c7030f9ea25748046bfe8797905bdbe5`).
These are Xvfb/software-display measurements, not physical WSLg or a
certified local SSD configuration.

From the repository root, rebuild the Release addon, optimized Web preview,
and packaged editor for the selected revision. Run sequentially on an idle
host, retaining stdout and stderr separately:

```sh
for workload in stage-transform room-label; do
  NOVELTEA_AUTHORING_PROFILE=1 node editor/scripts/benchmark-native-stage-patches.mjs \
    build/native-authoring-host/noveltea-authoring-node.node feature-lab,500,5000 12 "$workload" \
    > "676-$workload.json" 2> "676-$workload-work.log"
done
for count in 295 500 5000; do
  NOVELTEA_FIELD_BENCHMARK_STAGE=1 NOVELTEA_FIELD_BENCHMARK_RECORDS="$count" \
    NOVELTEA_PROJECT_EDIT_PROFILE=1 node editor/scripts/benchmark-packaged-project-fields.mjs \
    > "676-packaged-$count.log" 2>&1
done
xvfb-run -a pnpm -C editor exec electron scripts/certify-stage-transform-delta.cjs
NOVELTEA_AUTHORING_NODE_ADDON="$PWD/build/native-authoring-host/noveltea-authoring-node.node" \
  node editor/scripts/certify-native-authoring-cross-system.mjs build/cli/linux/noveltea --candidate
```

The direct harness uses temporary Feature Lab copies, a benchmark World Stage,
and independent synthetic Stage records to reach each requested physical count.
The native session admits the target and up to twelve unrelated owners. Fifty
warm operations follow five warm-ups. Ten cold trials open fresh sessions
without dropping OS page caches. Packaged testing opens the actual Editor,
uses its production Stage gesture pipeline and durability path, and measures
50 acknowledged drags after five warm-ups.

## Results

### Diagnostic-heavy PatchAck follow-up (#669)

December 3, 2026, local WSL Release addon, 20 warm samples per case after
five warm-ups; alternate transform patches with a matching diagnostic
generation and a caller that requires a complete diagnostic publication.
The fixture has 0, 500, or 5,000 distinct unresolved RML stylesheet warnings.

| Warnings | Known generation p95 (ms) | Known max bytes | Full reply p95 (ms) | Full max bytes |
|---:|---:|---:|---:|---:|
| 0 | 0.19 | 1,806 | 0.19 | 1,804 |
| 500 | 0.69 | 1,806 | 1.14 | 154,085 |
| 5,000 | 3.08 | 1,806 | 10.73 | 1,534,586 |

Matching generations avoid diagnostic serialization, transport and decoding;
the benchmark also verifies the exact ordered findings against a full
snapshot after moving all warning source locations. Native snapshot copies
and exact equality comparisons can still scale with the diagnostic count.
These timings are addon-call timings (including native publication), not
durable editor acknowledgment timings or independent complete-validation
query timings. The previously certified ordinary-edit scale and packaged
viewport measurements below are unchanged.

All latency pairs below are p50 / p95 in milliseconds, rounded.

| Native phase | Feature Lab (295) | 500 | 5,000 |
|---|---:|---:|---:|
| Warm transform patch | 0.358 / 0.417 | 0.359 / 0.405 | 0.378 / 0.417 |
| Warm Room label patch | 3.773 / 4.324 | 3.839 / 4.328 | 3.945 / 4.649 |
| Transform known-generation query | 0.047 / 0.075 | 0.047 / 0.072 | 0.071 / 0.101 |
| Room label single-owner delta query | 0.056 / 0.076 | 0.054 / 0.071 | 0.064 / 0.088 |
| Cached full native graph method, transform | 0.076 / 0.134 | 0.072 / 0.116 | 0.172 / 0.300 |
| Cached full native graph method, label | 0.070 / 0.116 | 0.077 / 0.122 | 0.167 / 0.291 |
| Cached full N-API conversion, transform | 1.889 / 4.583 | 1.968 / 4.842 | 2.940 / 6.477 |
| Cold Stage open + inspect | 232 / 301 | 250 / 259 | 679 / 697 |
| Cold Stage first full graph | 529 / 555 | 562 / 581 | 1433 / 1461 |
| Cold Stage first patch after graph | 2.909 / 3.318 | 2.842 / 3.113 | 3.093 / 3.462 |
| Cold Room open + inspect | 345 / 421 | 368 / 425 | 802 / 827 |
| Cold Room first full graph | 530 / 550 | 565 / 592 | 1444 / 1487 |
| Cold Room first patch after graph | 8.920 / 9.672 | 8.975 / 9.630 | 9.133 / 9.730 |

Maximum serialized transform acknowledgments: 1,901 bytes at all scales;
unchanged graph proof reply: 61 bytes. Label acknowledgment: 22,522 bytes;
single-owner graph delta: 903 bytes, invariant across scales. Explicit full
graph replies are 1,682,456 / 1,747,711 / 3,210,736 bytes; their N-API
conversion is not the cached native-method timing or the normal edit path.
Across all 300 measured warm native patches, work counters show exactly
one owner clone and one graph record contribution, zero Project snapshot
assemblies, zero editor-wide record contribution checks and zero full graph
assemblies. Full snapshot parity and Undo to clean pass in every fixture.
Both workload JSON reports pass every automated gate.

Batch CPU time (ms) for transform: 38.445 / 32.373 / 34.544;
label: 237.167 / 240.036 / 258.120. Net process RSS changes (bytes) for
transform: -11,427,840 / 0 / 0; label: -11,161,600 / -16,097,280 /
-35,921,920. These are process-wide batch measurements and bounded work
counters, not per-phase allocation counts or peak RSS; negative RSS changes
must not be interpreted as negative allocations.

| Packaged editor phase | 295 | 500 | 5,000 |
|---|---:|---:|---:|
| Proposal | 0.10 / 0.18 | 0.14 / 0.22 | 1.71 / 2.09 |
| Worker roundtrip + main merge | 2.38 / 3.32 | 2.43 / 5.75 | 2.34 / 16.81 |
| Recovery file fsync | 3.48 / 7.29 | 3.88 / 4.23 | 3.23 / 4.75 |
| Recovery directory fsync | 2.95 / 5.83 | 2.85 / 3.24 | 2.98 / 4.85 |
| Recovery checkpoint total | 8.10 / 13.27 | 8.07 / 10.27 | 7.79 / 10.00 |
| IPC including worker and recovery | 11.94 / 20.04 | 21.11 / 25.33 | 13.09 / 26.02 |
| Renderer store publication | 0.16 / 0.38 | 0.28 / 0.42 | 0.21 / 0.39 |
| Proposal to durable store publication | 12.40 / 20.63 | 21.84 / 25.78 | 15.50 / 28.14 |
| Release to caller-observed completion | 63.35 / 75.67 | 99.83 / 114.23 | 174.21 / 194.31 |
| Focused delta transport roundtrip | 5.18 / 13.31 | 8.48 / 16.08 | 8.70 / 14.28 |

Overlapping phases and independently sampled percentiles are not additive.
All three runs perform zero graph IPC calls across 55 warm transforms.
The proposal-to-durable-renderer-store boundary passes the 35 ms target.
The slower caller-observed completion and focused transport remain visible;
neither is a claim of sub-35 ms presentation or sub-5 ms transport.
The isolated optimized WASM test measures compatible delta application
at 0.255 / 0.675 ms (Canvas 2D) and 0.285 / 0.455 ms (World 3D).
Active native gesture sampling measures 0.005 / 0.010 ms and
0.010 / 0.015 ms respectively. There is no earlier-acknowledgment gate
on consecutive native gestures; physical pointer-to-pixel latency is not
established to be literally zero.

### Explorer publication follow-up (maintainer's WSL2 host)

The maintainer ran the 5,000-record packaged desktop benchmark on an
Intel Core Ultra 7 265K, Node 24.18.0, Electron 43.1.1, Chromium
150.0.7871.114. Durable publication was 9.54 / 23.17 ms (p50 / p95);
caller-observed completion was 87.12 / 99.62 ms. All 55 warm patches,
zero graph IPC, the slow-ack queue, cancellation, Undo/Redo and saved
readback passed. Manual movement was reported substantially smoother.
Gizmo appearance and missing selection feedback are deferred to #688.
The benchmark launcher now explicitly uses the basic Chromium password
store on Linux for its disposable profile, avoiding keyring setup dialogs.

Renderer CPU profiling reproduced the completion gap on the same host
in isolated Xvfb sessions (CPU comparison only, not hardware GPU
certification). Project Explorer's per-row diagnostic-severity selector
accounted for about 70% of sampled post-publication time: unrelated
status, timeline and Project store updates each caused thousands of
rows to scan the same immutable diagnostic array. Collapsing Stages
reduced the median paired post-publication gap from 78.60 to 13.50 ms
(17 post-warmup pairs each; the collapsed run later timed out waiting
for a live Inspector transform).

The fix indexes diagnostics by immutable array identity, preserves
owner-path attribution and collection deduplication, and virtualizes the
expanded Project and Files row ranges using TanStack Virtual. Active-tab
reveal uses the logical row index instead of requiring an existing DOM
row. The unused sidebar-wide duplicate tree construction is removed.
The packaged field harness now reveals offscreen rows by scrolling the
actual Explorer viewport.

| 5,000 records, expanded Stages | Before p50 / p95 | After p50 / p95 |
| --- | ---: | ---: |
| Mounted Explorer rows (sample) | 4,724 | 30 |
| Durable publication (ms) | 8.46 / 12.21 | 9.19 / 11.41 |
| Caller-observed completion (ms) | 85.36 / 92.32 | 20.46 / 27.81 |
| Release to acknowledgment (ms) | see baseline log | 20.62 / 27.99 |
| Paired post-publication gap, median (ms) | 78.60 | 11.08 |

The optimized profiled run completed 55 warm gestures (50 measured),
zero graph IPC calls, slow-ack queue, cancellation, Undo/Redo, pixel
change and saved readback. Focused-delta transport was 2.02 / 3.89 ms.
The candidate package was built from `435a77f6b` plus the Explorer
follow-up changes; app.asar SHA-256:
`65f80781327cc34b0fa94cd14bdf33c37f3d1082a890eb8268d954e776a5eff4`.
Local WSL host profiles/logs are under `/tmp/nt-676-cpu/`:
`profile-5000-expanded-before.json`, `profile-5000-collapsed.json`,
`profile-5000.json`, `run5000.log`, `run5000-collapsed.log`,
and `run5000-virtual.log`. Re-run the packaged field benchmark with
`NOVELTEA_FIELD_BENCHMARK_STAGE=1 NOVELTEA_FIELD_BENCHMARK_RECORDS=5000`.
The maintainer repeated the same 5,000-record benchmark on the physical
WSLg desktop after virtualization, with 55 patches, zero graph IPC,
pixel change, slow queue, cancellation, Undo/Redo and saved readback all
passing:

| Metric (ms) | Before p50 / p95 | After p50 / p95 |
| --- | ---: | ---: |
| Proposal to durable publication | 9.54 / 23.17 | 8.58 / 11.79 |
| Command completion | 87.12 / 99.62 | 20.08 / 23.30 |
| Release to acknowledgment | 87.31 / 99.88 | 20.21 / 23.45 |
| Focused-delta transport | 5.89 / 7.78 | 2.16 / 2.36 |

The physical responsiveness concern is resolved; the maintainer reported
smooth movement. The cosmetic gizmo/selection enhancement is #688.

## Regression evidence and disposition

The packaged benchmark completed 55 warm gestures at each size, two
same-node gestures with a 500 ms injected acknowledgment delay, Escape
cancellation, Undo/Redo, changed viewport PNG and durable YAML readback.
The initial 5,000-record runs failed after 2 and 34 gestures. The final
run passes after avoiding unrelated Explorer reconstruction and treating
revision-preserving working-file import probes as non-invalidating. A
probe never authorizes destructive graph commands; confirmed changes,
warnings and failures still invalidate speculative intent.
The optimized Electron/WASM certification separately covers same-node
and different-node consecutive input, stale retirement, compatible full
replacement, and lease clearing. It is not the complete packaged matrix.

Native authoring suite: 50/51 initially; the material differential harness
used the retired full-snapshot reply shape. After correction, that test
passes. The standalone CLI/editor cross-system candidate test passes
after updating its legacy acknowledgment assertions. The full editor
run had 2,830 passing, 19 skipped, and two license-generator timeouts
under concurrent workloads; the license tests passed on the focused
rerun with a longer timeout. Explorer focused tests: 34 passed.
Final StageEditor and native command-store tests: 43 passed, including
the probe/graph authority regression. Editor check passed.

Raw logs on the benchmark host: `build/reports/676-final-{stage-transform,room-label}.json`,
corresponding `-work.log` files, `676-packaged-stage-{295,500,5000-probe}.log`,
`676-widget-preliminary.log`, `676-native-suite.log`, `676-material-retest.log`,
`676-cli-parity.log`, `676-editor-suite.log`, `676-probe-retest.log`,
`676-explorer-test.log`, `676-final-check.log`, and `676-final-focused.log`.

### Extended packaged lifecycle certification

The final lifecycle candidate was built from `435a77f6b` plus the source
changes committed in `7fe6dff09`, app.asar SHA-256
`0e65629aee5fffbcc186ddedc28ac535e20f6b29da7ed1abe784e992dbec4b87`.
On the maintainer's WSL2 host under Xvfb/software display, the final
packaged p95 results were:

| Metric (ms) | 295 | 500 | 5,000 |
| --- | ---: | ---: | ---: |
| Durable publication | 14.56 | 10.55 | 15.66 |
| Caller-observed completion | 22.33 | 19.46 | 29.89 |
| Focused-delta transport | 2.29 | 6.29 | 2.74 |

The isolated optimized WASM rerun measured delta application at 0.25 ms
p95 (Canvas 2D) and 0.35 ms p95 (World 3D); gesture sampling was 0.010 ms
p95 in both. Transport includes scheduling and is not the apply-only gate.
All 55 warm patches and zero graph IPC checks pass at all three sizes.

Reproduce the extended certification with the packaged candidate:

```sh
for count in 500 5000; do
  NOVELTEA_FIELD_BENCHMARK_STAGE=1 \
    NOVELTEA_FIELD_BENCHMARK_RECORDS="$count" \
    NOVELTEA_FIELD_BENCHMARK_STAGE_CERTIFY=1 \
    pnpm -C editor run benchmark:packaged-fields
done
```

The prepare and recovery runs both pass at 500 and 5,000 records. They
exercise same-node and cross-node queues, native rejection and rollback,
Undo/Redo, save/reopen, external Stage edits during an active drag, camera
pan continuity, forced process termination and restoration of an
acknowledged unsaved transform. The external edit exposed an IPC allowlist
omission for Stage and Composition owners; it was corrected using the
shared collection registry and covered by regression tests. At 500 records
the camera acknowledgment frames match exactly (241,794 pixels). At 5,000,
the 22,592-pixel white scene mask matches exactly and 445 other pixels differ
(0.184%, within the explicit 0.5% overlay tolerance); gizmo appearance is
tracked independently in #688. The packaged offline recovery/candidate
repair smoke test passes as well. Local logs: `/tmp/nt-676-cert295-final.log`,
`/tmp/nt-676-cert500-5.log`, `/tmp/nt-676-cert5000-final.log`, and
`/tmp/nt-676-final-smoke.log`. Native CTest: 51/51, focused Phase 1 regressions:
8/8, CLI/editor parity and optimized WASM certification pass. These rerun
the affected gates, not the entire unrelated #664 certification matrix.

The native-enabled full editor suite initially passed all assertions but
reported a late virtualizer debounce after test teardown. Commit
`83a61160b` uses Electron's native scrollend event and models that event
in the test harness. The focused Explorer suite (26/26), editor check,
and final native-enabled full editor run pass: 2,838 passed, 17 skipped,
zero failures or unhandled errors (345 passed test files, 4 skipped).
The final suite log is `build/reports/676-closure/editor-suite-final.log`
on dev-lawdeep. The packaged lifecycle measurements precede this narrow
scroll-completion fix; the fix is verified by the focused and full suites.

Additional allocator traces (`heaptrack`, dev-lawdeep, separate instrumented
runs of the native harness) are in `build/reports/676-closure/alloc-{500,5000}.zst`
with corresponding logs. Whole-process cumulative allocation counts are
85,642,731 and 209,636,505, respectively, including session open, initial
graph construction and all benchmark operations. They must not be interpreted
as warm-patch allocation counts or compared to uninstrumented latency gates.
Exact cross-process CPU/allocator attribution for every individual phase is
not complete; #689 tracks that measurement enhancement separately from the
passing latency, bounded-work and lifecycle gates. No new allocator budget
is inferred from those traces.

## Human acceptance handoff

Use a fresh packaged editor and disposable Feature Lab plus 5,000-record
copies, on native Linux and on WSLg. Record package/commit, host, display
backend, GPU, storage location, measured timings and any visible regression.
Repeat the packaged harness with
`NOVELTEA_FIELD_BENCHMARK_DISPLAY=physical` on a graphical desktop, then
exercise actual mouse/keyboard input rather than relying on synthetic events:

- [ ] Canvas 2D and World 3D: select, move, rotate and scale; verify gizmos,
  selection, and visual continuity through release and acknowledgment.
- [ ] Rapid same-node and different-node gestures under delayed native
  acknowledgments; observe that a second drag does not wait for the first.
- [ ] Escape and focus loss cancel the active drag without discarding an
  already released gesture; rejected commands reconcile without stale overlays.
- [ ] Undo/Redo, Save/Save All, close and reopen; confirm rendered and saved
  transforms match. Verify recovery of acknowledged unsaved edits after a crash.
- [ ] External edits and conflicts; verify old speculative overlays retire,
  no accidental overwrite, and the preview recovers.
- [ ] Pan, zoom, orbit/fly, physical camera continuity, selection and
  Composition read-only behavior; check for flicker, frozen frames or jumps.
- [ ] Record physical WSLg durable acknowledgment and presentation evidence;
  obtain maintainer sign-off on any host-dependent variance.

The maintainer has verified smooth movement on the physical WSLg desktop
and the 5,000-record automated desktop timings above. The remaining
individual physical-display checks are handed off, not represented as
completed human tests; the extended automated evidence covers the affected
transaction and scene-continuity cases. Gizmo/selection appearance remains
in #688.
