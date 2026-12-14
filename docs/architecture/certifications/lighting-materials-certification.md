# Lighting & Materials V2 certification (#805)

**Status: in progress.** ADR 0015 remains proposed; no V2 acceptance is
claimed. Development base: `abd25066cc3e180f239130a003f19a58be534c16`.

## Evidence and outstanding gates

| Gate | Status |
| --- | --- |
| Permanent Lighting Reference | Authored PBR, toon/custom material, shadows, unlit/stacked isolation, light/metered material scrub, overflow, Stage/Room resolution, Composition and Controller witnesses. Native admission/render still needs verification. |
| Oracle unit checks | Four passing independent Python tests: channel tolerance and exact matching threshold, blank-image rejection, BGRA channel normalization and invalid region rejection. Generated GLB and PNG bytes match their generator. All 29 fixture records and the manifest passed the current editor sparse YAML projection and Zod schemas. Python compilation and JavaScript syntax checks passed. |
| Native / Editor WebGL2 | Readback drivers and fixed semantic subregions implemented, including repeat seeks at 0 and 500 ms. Native and Web execution, shader compilation and per-region thresholds remain unverified. |
| Shadows | Native counterfactual driver isolates each shadow map, caster and receiver, tests blended exclusion and stacked Stage isolation. Existing backend sharing/exhaustion rollback coverage extended with a no-shadow allocation assertion. Actual native execution remains unverified. |
| Six-axis invariance | Static scrub driver and authored runtime resolve, Composition, Controller and finite cue witnesses exist. Matched live playback, Save/Load, Rollback, Semantic Skip, Replay and Pause driver and execution remain outstanding. |
| Feature Lab | Applicable (player-visible lighting); dedicated reference fixture added as specified. Feature Lab integration and full baseline test run remain outstanding. |
| #653 matched performance | Both baseline/candidate legs, p50/p95 gates and counter equality remain outstanding. |
| Native, Web, Android, editor and policies | Full CTest, Web debug and actual editor preview builds, Android Gradle/policy, editor checks/tests, format/C++/module/schema policy and CLI link closure remain outstanding. |

The initial isolated build needed the configured shell environment, a fresh
CMake cache for shared dependencies, and the repository-pinned Node 24.18.0
instead of the shell default 24.16. The corrected native CLI bootstrap passed
the authoring graph metadata and CLI inventory subchecks; full native build
and candidate qualification are not attested here.

See [Lighting Reference](../../../tests/projects/lighting-reference/README.md)
for repeatable commands. Record clean-candidate evidence and any explicit
maintainer dispositions before accepting ADR 0015 or closing #805/#795.
