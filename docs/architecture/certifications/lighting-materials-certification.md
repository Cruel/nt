# Lighting & Materials V2 certification (#805)

**Status: implementation accepted for integration (2026-12-14).** The
maintainer directed completion of #805 with the remaining duplicate compiler
parity discrepancy assigned to #817, Android waived, and broader regression
qualification left to CI rather than further lengthy local jobs. ADR 0015 is
accepted. This disposition is not a claim that the entire V2 matrix passed
at a single revision. V3 release qualification is unchanged.
Development base: `abd25066cc3e180f239130a003f19a58be534c16`.

## Evidence and outstanding gates

| Gate | Status |
| --- | --- |
| Permanent Lighting Reference | Authored PBR, toon/custom material, shadows, unlit/stacked isolation, light/material scrub, overflow, Stage/Room resolution, Composition and Controller witnesses. Native admission including explicit blend-only caster rejection passed. |
| Oracle unit checks | Four passing independent Python tests: channel tolerance and exact matching threshold, blank-image rejection, BGRA channel normalization and invalid region rejection. Generated GLB and PNG bytes match their generator. All 29 fixture records and the manifest passed the current editor sparse YAML projection and Zod schemas. Python compilation and JavaScript syntax checks passed. |
| Native / Editor WebGL2 | All five named regions passed at 1280×720; minimum matching fraction across every subregion and pinned sample was 1.0 with per-channel tolerance 3/255. All twelve auxiliary counterfactuals also passed. Evidence: `wasm-candidate/report.json`, checkout `140b4dbd8`, before the later Model/Character rebase. |
| Shadows | All twelve auxiliary counterfactuals passed (three maps, casters, receiver, blended exclusion, stacked Stage isolation, day/night and overflow). Native render-backend suite passed 147 cases / 4,866 assertions, including sharing, exhaustion rollback and unshadowed allocation. |
| Six-axis invariance | Complete permanent native Debug player driver passed all 13 witnesses on the rebased `4040c8bf7` binaries, including Room resolution, Composition binding, disposable flicker, Controller persistence and semantic Replay, finite cue playback at 0/500/1500 ms, retained Save/Load, rollback/re-crossing, Pause, and host primary-press Semantic Skip. Evidence: `rebased-player/report.json`. |
| Feature Lab | Applicable; added World3D Lighting & Materials catalog station with PBR/toon/unlit primitives, directional shadows and a gameplay-clock point light pulse. Catalog validation passed (28 scenarios, 190 checks). Rebuilt CLI validated the project successfully; remaining findings were a Room-description warning and existing intentionally noninteractive hotspot information. |
| #653 matched performance | Passed the unmodified comparator with same-host, clean devtools-disabled Debug candidate `bba5497d4` against historical `c1c7a9667`, using a repeat of the static clean leg and retained active/diagnostic/motion reports. See both original failed and confirmed passing results below. |
| Native, Web, editor and policies | Web Debug and Editor Preview builds completed; Linux formatting, runtime/dependency, module-boundary and schema-version policies passed on development revisions. Full native CTest at the earlier revision had 27 nonpassing cases (including five unbuilt registered executables and GPU timeouts). Rebased editor static checks passed; full editor test run had six nonpassing cases, with all 89 tests in the five affected files passing on targeted retest. Native focused rebuild and schema self-test passed, followed by 10/14 targeted retests and 2/4 remaining retests. Whole-suite exact-revision requalification remains with integration CI; no further lengthy local jobs per maintainer direction. |
| Native/TypeScript compiler and artifact comparison | Both remaining differential tests failed at the same Flow Prediction dependency-group count (90 TypeScript, 91 C++). Maintainer directed the native editor compiler cutover rather than maintaining duplicate lowering. #817 owns investigation, native regression replacement and retirement of the differential tests. The discrepancy is not a pass; CI still runs these tests until #817 lands. |
| Android | Maintainer explicitly waived Android certification for #805 on 2026-12-13. This host lacks Java and a configured SDK. Gradle/policy/device qualification is not claimed. |

The initial isolated build needed the configured shell environment, a fresh
CMake cache for shared dependencies, and the repository-pinned Node 24.18.0
instead of the shell default 24.16. The corrected native CLI bootstrap passed
the authoring graph metadata and CLI inventory subchecks; full native build
and candidate qualification are not attested here.

The rebased native compiler and benchmark completed, including sparse Character
discriminator validation. Retests of the semantic graph, CLI public contract,
Model reference, material channels, Model residency, native icon references and
native authoring CLI commands passed. Evidence: `native-retest.log` and
`remaining-parity-retest.log`. Native icon rename/delete admission and
Feature Lab localization sync expectations were corrected. A complete final
native CTest pass is not claimed.

The initial matched performance report `matched-2d-final/room-stage-gates.json`
records static p50/p95 112.83/154.61 ms (limits 61.96/102.36 ms) and active
56.37/89.59 ms (limits 62.48/103.45 ms). Spatial depth allocations were zero,
spatial color allocations one, spatial passes four, unchanged static structure
and batch rebuilds zero, and motion merged quads at least 63. The timing
variability is not confined to static rendering: the same active diagnostic
workload's trial p50s were 55.75, 120.56 and 117.78 ms with unchanged draw counts
(131), while render-thread p50 varied from 14.46 to 50.99 ms. This supports
variable host/software rendering throughput, not a proven static-specific code
regression. The failed initial measurement is retained.

A bounded repeat of only the static clean leg used the identical binary,
package, graphics configuration and 300-frame × three-trial protocol. All
three trials completed. The static p50/p95 medians were 54.60/87.19 ms,
7.5%/6.3% faster than the historical values (59.01/93.05 ms). The
unchanged comparator `check_matched_baseline` passed all timing and
counter gates using the repeat and the original remaining legs.
Evidence: `static-clean-retest.json` (SHA-256
`3a9d97ed904fac12022edb49f2130435b9293bbde73e119115a6d3e14c6502d5`),
`matched-2d-confirmed/room-stage-gates.json`. The original timing
failure was not reproducible; no engine change or tolerance adjustment was
made between these measurements.

Development checkpoint `b4ae5fdad` plus working changes: the authoring-release
host CLI completed (SHA-256
`04260d99456f93d37eed2a784dc108830cc81ccdc4b08598c9ecf2b8e8bcdd0e`).
Its matching worker SHA-256 is
`a7c3704d974fcdb7d6fd8c1c657cfd138ed274bab75a2e7d523cf5eeb69d5860`.
Native validation exposed a missing embedded nested `world/` varying definition:
the resource inventory was nonrecursive. The inventory now preserves relative
paths and tracks source-content changes. The rebuilt CLI passes admission.
The mixed blend caster fixture replaces an invalid
explicit blend-only cast request; a separate negative case checks that rejection.
Native development captures are under `build/reports/issue-805/dev-pbr/`
(1280×720 software OpenGL, Mesa llvmpipe). These are not clean final-candidate
evidence.

Subsequent development evidence is retained under `build/reports/issue-805/`:
`native-candidate/native-report.json` and `auxiliary-report.json` record all
native witnesses, `render-backend.log` records the backend suite, and
`feature-lab-validation.json` records successful native validation.
`player-package-fix/report.json` records the five passing live witnesses
after repairing strict Runtime Package admission for Engine3D pipeline fields.
The later Debug player at `5ae10f437` (SHA-256
`8f74caabada9152cd4c2eaf5429f132bfe10c5b8357b70b1ad1eadef4369c48f`)
removed the one-frame terminal Light flash at finite admission. Its
`player-package-fix/scene-player/finite-admission-fix.log` records
0.0, 0.299988 and 0.999958 intensity at the pinned gameplay timestamps.
An in-flight raw FastForwardInput is intentionally refused by the runtime
barrier; the player harness now drives the host primary-press route instead,
with the terminal realized Light value as the Skip oracle. Targeted evidence
is retained in `finite-skip-and-restore.log`, `finite-checkpoint-dev/` and
`finite-rollback-pause.log`. These reports are development evidence at different
revisions, not a single sealed V2 candidate.

See [Lighting Reference](../../../tests/projects/lighting-reference/README.md)
for repeatable commands. The outstanding compiler parity disposition is
tracked in #817; the normal CI matrix remains enabled and no unexecuted
checks are represented as passed.
