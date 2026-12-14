# Lighting & Materials V2 certification (#805)

**Status: in progress.** ADR 0015 remains proposed; no V2 acceptance is
claimed. Development base: `abd25066cc3e180f239130a003f19a58be534c16`.

## Evidence and outstanding gates

| Gate | Status |
| --- | --- |
| Permanent Lighting Reference | Authored PBR, toon/custom material, shadows, unlit/stacked isolation, light/material scrub, overflow, Stage/Room resolution, Composition and Controller witnesses. First native renders pass selected semantic regions; full admission awaits rebuilding the embedded shader inventory fix. |
| Oracle unit checks | Four passing independent Python tests: channel tolerance and exact matching threshold, blank-image rejection, BGRA channel normalization and invalid region rejection. Generated GLB and PNG bytes match their generator. All 29 fixture records and the manifest passed the current editor sparse YAML projection and Zod schemas. Python compilation and JavaScript syntax checks passed. |
| Native / Editor WebGL2 | Native development readback passed 12 PBR checks, four shadow-scene checks after strengthening the point-light witness, and four unlit checks. Stacked Room isolation reproduced exact black/red/green. Toon/custom shader, six-axis scrub and matched Web execution remain outstanding. |
| Shadows | Native counterfactual driver isolates each shadow map, caster and receiver, tests blended exclusion and stacked Stage isolation. Existing backend sharing/exhaustion rollback coverage extended with a no-shadow allocation assertion. Actual native execution remains unverified. |
| Six-axis invariance | Static scrub and initial Debug-player driver exist. The observer compiled; day/night static Room resolves produced mean RGB 203 and 48 respectively. Actual live driver execution, precise checkpoint comparisons and remaining cross-axis parity are outstanding. |
| Feature Lab | Applicable; added World3D Lighting & Materials catalog station with PBR/toon/unlit primitives, directional shadows and a gameplay-clock point light pulse. Catalog validation passed (28 scenarios, 190 checks). Native validation on the pre-fix CLI hits the same missing nested shader sources; full baseline playback remains outstanding. |
| #653 matched performance | Both baseline/candidate legs, p50/p95 gates and counter equality remain outstanding. |
| Native, Web, Android, editor and policies | Full CTest, Web debug and actual editor preview builds, Android Gradle/policy, editor checks/tests, format/C++/module/schema policy and CLI link closure remain outstanding. |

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
paths and tracks source-content changes. This fix still needs a rebuilt CLI
and a passing admission test. The mixed blend caster fixture replaces an invalid
explicit blend-only cast request; a separate negative case checks that rejection.
Native development captures are under `build/reports/issue-805/dev-pbr/`
(1280×720 software OpenGL, Mesa llvmpipe). These are not clean final-candidate
evidence. The Debug build was still in progress at this checkpoint.

See [Lighting Reference](../../../tests/projects/lighting-reference/README.md)
for repeatable commands. Record clean-candidate evidence and any explicit
maintainer dispositions before accepting ADR 0015 or closing #805/#795.
