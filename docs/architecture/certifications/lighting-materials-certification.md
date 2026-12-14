# Lighting & Materials V2 certification (#805)

**Status: in progress.** ADR 0015 remains proposed; no V2 acceptance is
claimed. Development base: `abd25066cc3e180f239130a003f19a58be534c16`.

## Evidence and outstanding gates

| Gate | Status |
| --- | --- |
| Permanent Lighting Reference | Authored PBR, toon/custom material, shadows, unlit/stacked isolation, light/material scrub, overflow, Stage/Room resolution, Composition and Controller witnesses. Native admission including explicit blend-only caster rejection passed. |
| Oracle unit checks | Four passing independent Python tests: channel tolerance and exact matching threshold, blank-image rejection, BGRA channel normalization and invalid region rejection. Generated GLB and PNG bytes match their generator. All 29 fixture records and the manifest passed the current editor sparse YAML projection and Zod schemas. Python compilation and JavaScript syntax checks passed. |
| Native / Editor WebGL2 | All five named regions passed at 1280×720; minimum matching fraction across every subregion and pinned sample was 1.0 with per-channel tolerance 3/255. All twelve auxiliary counterfactuals also passed. Evidence: `wasm-candidate/report.json`, checkout `140b4dbd8`, before the later Model/Character rebase. |
| Shadows | All twelve auxiliary counterfactuals passed (three maps, casters, receiver, blended exclusion, stacked Stage isolation, day/night and overflow). Native render-backend suite passed 147 cases / 4,866 assertions, including sharing, exhaustion rollback and unshadowed allocation. |
| Six-axis invariance | Actual Debug player passed Room resolve, Composition binding, disposable flicker, Pause, durable Controller Save/Load, Rollback and semantic Replay. Finite cue playback at 0/500/1500 ms and monotonic admission passed after the World Stage publication fix. Host primary-press Semantic Skip at 0/500 ms, retained Save/Load and settled endpoint, rollback/re-crossing and pause at all three timestamps passed in targeted runs. Complete permanent driver on rebased candidate remains outstanding. |
| Feature Lab | Applicable; added World3D Lighting & Materials catalog station with PBR/toon/unlit primitives, directional shadows and a gameplay-clock point light pulse. Catalog validation passed (28 scenarios, 190 checks). Rebuilt CLI validated the project successfully; remaining findings were a Room-description warning and existing intentionally noninteractive hotspot information. |
| #653 matched performance | Historical report located on the same host; matched devtools-disabled Debug benchmark built from clean `4040c8bf7`. Measurement and counter gates remain outstanding. |
| Native, Web, editor and policies | Web Debug and Editor Preview builds completed; Linux formatting, runtime/dependency, module-boundary and schema-version policies passed. Full native CTest at the earlier revision had 27 nonpassing cases (including five unbuilt registered executables and GPU timeouts). Rebased editor static checks passed; full editor test run had six nonpassing cases, with all 89 tests in the five affected files passing on targeted retest after fixing the sparse Character discriminator oracle. Native regression retests are outstanding. |
| Android | Maintainer explicitly waived Android certification for #805 on 2026-12-13. This host lacks Java and a configured SDK. Gradle/policy/device qualification is not claimed. |

The initial isolated build needed the configured shell environment, a fresh
CMake cache for shared dependencies, and the repository-pinned Node 24.18.0
instead of the shell default 24.16. The corrected native CLI bootstrap passed
the authoring graph metadata and CLI inventory subchecks; full native build
and candidate qualification are not attested here.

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
for repeatable commands. Record clean-candidate evidence and any explicit
maintainer dispositions before accepting ADR 0015 or closing #805/#795.
