# Animated Models V2 certification (#815)

**Status: in progress (2026-12-14).** The initial permanent fixture and
native witness are implemented. ADR 0016 remains proposed; neither V2
acceptance nor V3 release qualification is claimed.

Development base: `b325956dcfc5c688ca169bcf1160433f8f464fb7`.
The Linux Debug native CLI, engine worker and focused preparation helper were
built in the isolated checkout with `NOVELTEA_ENABLE_MODEL_3D=ON` and
`NOVELTEA_ENABLE_OZZ_ANIMATION=ON`; worker shaders were staged using
`noveltea-stage-engine-worker`. CLI SHA-256:
`640d845c8ef1ae319587f169159f3216f918fc7ce2e31df6cc7cf4434f674c85`.
These are development results, not a complete clean-revision V2 matrix.

## Evidence and remaining gates

| Gate | Disposition |
| --- | --- |
| Procedural fixture | Generated GLB byte check passed. Two meshes, joint 255 of a 256-joint skin, sparse position/normal/tangent deltas, all three scalar interpolation types, lit and shadow Stage records, a singular weighted-skin-basis asset, and a semantic 3D Character Room. |
| Native admission and deformation | `animated_model_reference_native` passed (90.04 s): asset inspection, multi-mesh morph binding, pinned binding rejection, analytical position and silhouette checks, eight layers with masked additive contributions, STEP/LINEAR/CUBICSPLINE, mirrored and non-uniform skin transforms, mesh visibility, repeated scrub, focused Model and Character pose/appearance renders. |
| Lit and shadow Stages | Expanded native CTest passed (309.10 s). Independent normal/tangent encoding, mirrored/nonuniform skinning and singular weighted-basis fallback passed. Lit opaque and masked shadows passed; disabling casting or removing the silhouette morph removed the corresponding shadow. |
| Editor WebGL2 | Fresh `web-editor-preview` build and `cxx-policy` passed. Deformation, layered-blend, skinning-lit and morph-shadows passed at 500 and 1200 ms, with repeat scrubs: all 56 compared subregions had 100% matching pixels and zero maximum channel error (thresholds: 99.5%, 3/255). After correcting interactive Model Character preparation, a separate fresh Web build and targeted Character Room parity run passed all six additional regions with exact pixel matches. An aggregate clean-revision run and six-axis parity remain open. |
| Renderer lifetime/counters | Actual Debug-player rest witness passed: zero dynamic morph vertex-buffer allocations across 11 observed frames with two independent zero-weight Model occurrences. Transition Material dual-revision buffer isolation remains open. |
| Runtime Model semantics | Actual Debug-player two-mesh Composition morph binding, analytically expanded dynamic bounds and authoritative joint-tracked input region hit passed at 500 and 1200 ms. Recorded durable morph override replay also passed. Crossfade interruption and the broader blocked-tracking negative witness remain open. |
| Character semantics | Focused CLI pose/appearance and native plus interactive Web Room cast readbacks at 500 and 1200 ms passed independent position, Idle additive translation, Expression morph and Appearance visibility expectations. Scene/Dialogue cues, Gesture/SFX, shared blink PRNG, Voice and ActiveText speech require the integrated live witness. |
| Six-axis and tooling | Permanent six-axis Stage with a two-mesh Composition morph binding passed targeted native/Web parity (eight exact region matches). Actual Debug-player Save/Load, Rollback, Semantic Skip, Replay and Pause passed, with independent static-scrub and live 30/60 Hz cadence oracles at 500 and 1200 ms. Feature gating, graphics-free link closure, release symbol exclusion and editor viewport raycasting remain to be certified. |
| Feature Lab applicability | Dedicated animated Model certification belongs here. Feature Lab must pass all authored 2D regression tests with unchanged `sc2:` Save Contract hashes; not yet run. |
| Matched #653 baseline | Two-leg matched `--check-phase4-gates` report not yet produced. |
| Remaining build and policy matrix | Editor Preview build and Web C++ policy passed; full native CTest, Web Debug, release-player build, editor checks/tests and remaining repository policies remain open. Android debug build/policy is also open: no Java executable or configured ANDROID_HOME was found on this host. No waiver is assumed. |

An initial probe against the older CLI showed correct morph stretching but
no joint-255 translation. That binary predated the normalized joint attribute
correction in #813. The fresh native build passed the independent geometric
oracle without weakening its expected positions. The old-binary result is
not a failure of the development revision above.

Expanded readback evidence is retained in
`build/linux-debug/reports/animated-model-reference/run-zfn3mn7p/report.json`
(development checkout `e4c811107`, dirty; includes the CLI, preparation and Web
artifact hashes and independent semantic measurements). The report is overall
failed, not a full parity pass. The Character Room's two native samples passed,
but the interactive preparation helper aborted before a Web document was emitted.
The debugger located the abort in `character_visual` in
`native_focused_room_projection.cpp`, indexing absent layered-2D `layers` on a
`model-3d` profile. An initial explicit rejection prevented SIGABRT.

The subsequent fix adds a typed presentation-only Model Character catalog to
interactive Room documents, deduplicated by Character and prepared Model Asset,
and reuses the runtime semantic Model resolver. It excludes gameplay property,
trait and inventory authority and does not transport `staticProject`. The Room
sample-time command admits Model Character Rooms while retaining the existing
generation and request sequence checks. Layered-2D Room wire behavior is unchanged.
The native focused preparation CTest passed (6.52 s), the editor shared contract
tests passed (10/10), and the rebuilt Web editor passed the targeted
`--stage character-3d` witness. The separate development evidence is
`build/linux-debug/reports/animated-model-reference/run-gtx1tnxv/report.json`
(checkout `3ab8308cc`, dirty): all six regions matched exactly with independent
geometry/visibility checks at 500 and 1200 ms and a repeat scrub. This resolves
the observed interactive Room parity blocker, not the full V2 matrix.

The initial six-axis development parity report is
`build/linux-debug/reports/animated-model-reference/run-er9mdjii/report.json`
(checkout `d6ec46050`, dirty). It records eight exact region matches at
500 and 1200 ms and the repeated scrub; the Composition input fans out to
both meshes. The subsequent Controller addition requires rerunning this
fixture on the clean revision. The dirty CLI initially correctly rejected
Runtime Package export without a bound compiler identity. After committing
and rebuilding with identity `1.0.0:git:d20fad01980c3f48b471779d57ef6e8c4e2f8b8a`,
the actual Debug player completed all ten witness groups. Evidence:
`build/linux-debug/reports/animated-model-reference/player-1797272794/player/report.json`.
This was a development run with a corrected Python oracle (dirty checkout):
joint matrices include the Stage occurrence's +2 metre Y translation,
while draw bounds are in Model occurrence space. Assertions independently
predict the exact translated and morph-expanded bounds for both meshes.
The replay issues the recorded durable Controller batch at 30 Hz rather
than replaying the physical key; both morph targets retain weight .25.
The CTest registration and final exact-revision matrix remain to be run.

## Acceptance

Complete the remaining fixture witnesses and retain exact-revision evidence
for all #815 acceptance gates. Do not promote ADR 0016 or close the
certification ticket based on partial or skipped results.
