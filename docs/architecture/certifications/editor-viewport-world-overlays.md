# World3D editor overlay raster certification (#691)

The editor overlay consumes the same evaluated World mesh commands, camera
matrices and surface dependencies as the admitted Stage output. The ordinary
runtime output and its write-only depth attachment are not modified.

The first WebGL2 experiment attempted to attach the runtime scratch depth
renderbuffer to a separate mask framebuffer. The shared attachment allocation
failed in the packaged Electron preview; the observed cyan pixels came from
the wireframe fallback. The accepted feasibility path instead replays the
admitted World geometry with alpha-tested depth into one editor-only
pooled color/depth target for each active screen output. In a single sequential
view, depth-only submission precedes the selected/hovered mesh submissions
with complementary LEQUAL and GREATER tests and no depth writes. A subsequent
screen composition samples the four mask channels (visible/hidden cyan and
visible/hidden amber). Strength preserves selected-over-hover precedence;
visible edges remain solid and hidden edges are dimmed and dashed.
Opaque geometry and silhouettes use a 0.05 alpha cutoff; blended geometry
uses 0.5 for editor depth so solid pixels in billboards and LayoutSurfaces
can obscure rear outlines while transparent holes and faint translucency do not.

The mask view borrows an unused Stage producer slot only after all critical
Stage submissions are admitted. The renderer declares sampled surface
dependencies in the same frame graph and uses its evaluated camera. Mask
allocation and transient capacity failures are non-critical: a clipped
wireframe fallback is composed in the same output order. Editor leases are
released after frame submission, so the next runtime admission is not starved
by editor allocations. Grid-only and idle requests do not allocate masks.
The ground grid is analytic in camera-relative coordinates and composited
before its output's authored color, without writing depth.

The #692 integration shares the focused editor registration and realized
Stage sample with this pipeline. Its indexed gizmos are submitted separately
to the post-composition Renderer views, not to the surface executor or mask
pool. A gizmo hit suppresses scene hover for that pointer sample; the
combined Electron witness also checks the same ray with no gizmo to prove
the underlying renderable is otherwise hoverable.

## Reproduce

From the repository root with the Web editor preview built:

```sh
xvfb-run -a editor/node_modules/.bin/electron \
  editor/scripts/certify-editor-viewport-pixels.cjs
```

The witness uses a 960×540 Electron viewport with SwiftShader WebGL2.
The initial plane is centered at depth 4, with a nearer plane covering only
its right edge. The left and right edge pixel regions are x=36.5–39.5% and
x=60.5–63.5%, y=35–65%. The initial depth replay produced 324 solid cyan
pixels on the left and 324 dim cyan pixels on the right, with zero solid cyan
pixels in the hidden region. The nested Composition fixture produced the
same counts in amber. The harness compares against an unadorned baseline
and also exercises hover, a later opaque World output, a generated alpha
cutout texture, grid toggling, non-renderable helpers, and a billboard.
The same witness at 2× device scale (1920×1080 physical pixels) produced
1,296 pixels in each edge region, preserving logical outline width:

```sh
xvfb-run -a -s '-screen 0 2400x1600x24' editor/node_modules/.bin/electron \
  --force-device-scale-factor=2 editor/scripts/certify-editor-viewport-pixels.cjs
```

The original orthographic grid witness measured a fixed distance fade at
heights 5, 45, and 85. That policy has been superseded by the adaptive
workspace grid: current witnesses compare screen-space grid pixels at
heights 5 and 1500 and across powers of ten in visible extent. The native
readback also checks primary versus secondary line contrast and perspective
distance scaling.
The mixed-state fixture independently samples the selected read-only rear
plane and hovered writable foreground plane.
The blended cutout occluder fixture reproduced the original depth-write-only
classification error (44 solid pixels behind the opaque stripe). The
alpha-tested replay produces 176 solid pixels through the hole, 44 dim pixels
behind the stripe, and zero solid pixels in that stripe. At 2× device scale
the corresponding counts are 696 and 176, with zero solid pixels in the
stripe. The existing reference-B package transform-delta certification also
exercises hover on the actual material-sampled LayoutSurface: 824 cyan
pixels changed and all cleared on leaving Edit.

For native readback:

```sh
cmake --build --preset linux-debug --target noveltea_editor_viewport_readback_verifier
xvfb-run -a ctest --test-dir build/linux-debug \
  -R '^noveltea_editor_viewport_readback_verifier$' --output-on-failure
```

The native target stages editor-only shader binaries in a private test asset
tree rather than adding them to runtime assets. It exercises the actual
Renderer and the same depth/mask compositor, including a full surface pool.
The final native witness passed alongside the domain suite (29 cases,
313 assertions), presentation suite (187 cases, 7,676 assertions) and render
backend suite (121 cases, 2,911 assertions).

For the release exclusion gate:

```sh
cmake --preset linux-release -DBUILD_TESTING=OFF
cmake --build --preset linux-release --target noveltea-player cxx-policy
nm -C build/linux-release/apps/player/noveltea-player | \
  grep -E 'set_editor_world_overlays|draw_editor_world_outline|submit_editor_outline|submit_editor_bounds|create_editor_mask_surface|editor_bounds_texture|submit_editor_grid|draw_editor_gizmos|EditorWorldOverlayFrame|EditorGizmo'
find build/linux-release -type f \( -name 'editor_outline*.bin' -o -name 'editor_bounds*.bin' -o -name 'editor_grid*.bin' -o -name 'editor_world_solid*.bin' -o -name 'editor_gizmo*.bin' \)
```

The final two commands should produce no matches. This gate is in addition
to the native counter-delta checks for Preview and grid-only Edit.

## #695 hard-transform and release certification

Certification started from #694, `f65d92c06`, on
`refactor/spatial-presentation`. The added test and documentation changes
do not alter the runtime implementation. Local raw logs, symbol lists and
exported packages are under `build/reports/spatial-695/`. Xvfb and
SwiftShader are headless witnesses, not a physical GPU/display sign-off.

### Geometry and pixel witnesses

The editor-enabled Linux Debug build in `build/issue-694-linux` passed
the presentation suite (200 cases, 27,246 assertions) and the native bgfx
readback verifier. The two nonrepresentable World TRS cases latch Local
at gesture start even before motion. A reflected similarity ancestor
preserves the authored signed scales for rotation and uniform scale.
The existing frozen-basis, queued pivot replay, resize, marquee, snap,
grazing-angle and framing tests remain in that suite.

Both native and Electron comparisons classify a pixel as changed only
when any RGB channel differs by more than 12. Native readback uses a
128×128 target with a second World output covering the right half.
The fixed hole and stripe regions use x=[94,100), y=[52,76) and
y=[35,41), respectively. Clear and alpha holes preserve rear outline
pixels; opaque coverage hides them. Preview removes the outline.

The Electron 960×540 fixture additionally verifies the earlier X-handle
region x=52–55%, y=47–53%, with pointer x=0.5+60/1920, y=0.5.
The stacked rear outline uses x=60.5–63.5%, y=42–58% (hole) and
y=31–35% (stripe). The same-output depth replay, stacked alpha and
read-only witnesses produced:

| Region | Changed | Solid cyan | Dim cyan | Amber |
| --- | ---: | ---: | ---: | ---: |
| Visible selected edge | 324 | 324 | 0 | 0 |
| Occluded selected edge | 324 | 0 | 324 | 0 |
| Read-only visible edge | 324 | 0 | 0 | 324 |
| Stacked cutout hole | 176 | 0 | 176 | 0 |
| Stacked cutout opaque stripe | 0 | 0 | 0 | 0 |
| Same-output cutout hole | 176 | 176 | 0 | 0 |
| Same-output opaque stripe | 44 | 0 | 44 | 0 |

The hidden read-only edge has 324 dim amber pixels. The same X-handle
region under an orthographic camera has 46 changed pixels and highlights
on native hover; the whole frame returns to the unadorned baseline in
Preview. A Canvas image uses a camera rotation of 20°, zoom 1.2,
parallax reference distance 1000, node zpos 1000, zzoom false and
authored rotation 30°. Bounds region x=45–55%, y=41–59% has 1,146
changed pixels; the pivot crosshair region x=48–52%, y=46–54% has 191.
After dragging the pivot and retiring the paired transform delta, the
entire Preview frame has zero changed pixels. The delta includes the
full authored transform (including original rotation), not just the
sparse gesture pair.
At 2× scale the bounds/crosshair witness has 4,594/754 changed pixels;
the final Preview difference remains zero. The exported reference-B
fixture also passed the delta harness with 8,741 baseline cyan pixels,
10,120 selected cyan pixels, 28,412 authored red pixels and 824 monitor
hover pixels. The standalone Edit-by-default and lease/generation
checks are exercised by the Stage Editor regression tests.

**Known stacked-output limitation:** the earlier X handle is clipped and
unpickable even through a later transparent clear or alpha hole. In an
empty later viewport the hover cursor is crosshair and no drag starts;
over the later opaque or alpha-cutout mesh the cursor is move and the
later mesh owns the click, including inside the transparent hole.
Color/outline composition and pointer admission therefore differ. The
native and Electron tests preserve this characterization for #684,
not a claim of per-pixel Room ownership.

### Latency and input

The optimized Web editor preview was rebuilt and
`certify-stage-transform-delta.cjs` passed with the overlay registered
before measuring the 110 deltas (10 warm-up, 100 measured) and a
lease-correlated native hover sample before each delta. The 102 active
native gesture samples per space exercise the same export as the widget:

| Space | Delta p95 (ms) | Active sampling p95 (ms) |
| --- | ---: | ---: |
| Canvas2D | 0.230 | 0.010 |
| World3D | 0.405 | 0.010 |

The Stage host-surface regression sends 360 pointer events over 120
animation frames and asserts exactly one latest-point sample per frame.
The actual preview transport hook test sends 120 hover samples through
its MessageChannel and asserts that preview-session/reload IPC is never
called. The delta harness additionally bundles the actual Stage input
surface, transport hook, event routing and production preload into an
Electron BrowserWindow hosting the native preview. Across 360 synthetic
pointer events, it observes 120 latest-point native samples, the final
native hover reply and zero main-process IPC calls. Every production
invoke channel is registered for observation; send and sendSync events
are observed separately. Positive controls exercise the real preload
getAppInfo invoke and send/sendSync. This is a headless integration
witness, not a physical pointer sweep. To run just this check:

```sh
xvfb-run -a editor/node_modules/.bin/electron \
  editor/scripts/certify-stage-transform-delta.cjs --host-hover-only
```

The existing delta suite
also exercises acknowledgement-independent releases, rejected
external conflicts, all eight Canvas handles and queued paired-pivot
retirement. Stage Editor tests cover command history/flush behavior
and restoring the prior tool after multi-selection.

The combined rerun with the exported reference-B package and real host
hover witness measured 0.470/0.500 ms delta p95 (Canvas/World) and
0.010/0.015 ms active sampling p95, still below the #669 limits of
5 ms and 1 ms. Linux and Web C++ policy and clang-format 18.1.8 passed.
The complete editor check and test suite passed (340 test files,
2,697 tests passed; 15 files and 223 tests skipped by configuration).
The full rerun used a 15-second per-test timeout because unrelated
tests timed out during the concurrent build on the first attempt.

### 2D player counter parity

The original shared Linux Debug preset had a stale dependency-cache
fingerprint. A fresh editor-disabled Debug benchmark build was made
in `build/issue-695-benchmark` and the current CLI exported both
Feature Lab workloads. The three-frame admission smoke matched the
post-#662 baseline (`build/reports/spatial-662-candidate-final`) in
each diagnostic frame: four spatial passes, one color allocation and
zero depth allocations. The ordinary Preview no-allocation assertions
also passed in the native overlay readback suite.

The baseline and current manifests have the same pinned fixture tree,
1280×720 viewport, fixed-step clock, and byte-identical static and active
package SHA-256 digests. The benchmark records a dirty source tree due
to the certification-only test and documentation edits. The full
comparison uses 300 frames × three repeats per workload/profile;
its reports are in `build/reports/spatial-695/benchmark-full/`.
All four reports completed (3,600 measured frames total). Each of the
900 static and 900 active diagnostic frames exactly matched the baseline:

| Workload | Spatial passes | Pooled color allocations | Depth allocations |
| --- | ---: | ---: | ---: |
| Static (baseline and candidate) | 4 | 1 | 0 |
| Active (baseline and candidate) | 4 | 1 | 0 |

Timing is not a hardware-performance certification: the Xvfb software
renderer shared the machine with the editor suite and format check.

### Release isolation

The CLI was rebuilt using Node 24.18.0. Its Linux authoring Release build
also supplies an unstripped `noveltea-player` with a retained `.symtab`
and `NOVELTEA_ENABLE_EDITOR_VIEWPORT:BOOL=OFF`. The scanner found 1,114
`ViewportEditOverlay::` matches in the enabled presentation test binary
and all three concrete Renderer overlay submission entrypoints in the
enabled native readback binary. It found zero concrete viewport/overlay
implementation symbols in the Release player. The generic
`EngineTooling::set_focused_stage_overlay` registration remains an
unconditional tooling boundary and is not counted as editor rendering.

The stale-staging witness copied the ten real editor shader binaries
(five vertex/fragment program pairs) from the editor-enabled build into
both a copy of the runtime shader source and the release staging
destination, then ran `cmake/StageNovelTeaAssets.cmake` against that
contaminated source with `NOVELTEA_SHADER_VARIANTS=glsl-330`.
The resulting player runtime-assets contain zero editor shaders.
The current CLI also exported `tests/projects/spatial-reference-b` to
`build/reports/spatial-695/reference-b.ntpkg`; ZIP entry inspection found
zero editor-only shader entries. This is an actual package export,
not a source filename search.

### Maintainer physical-display sign-off (required; not yet recorded)

Perform each check on **both native Linux and WSLg** with the built editor
and a physical display. Record the branch/commit, OS, renderer, display
scale, result and any reproduction details in a comment on #695. A
headless pass does not satisfy this checklist.

| Check | Linux | WSLg |
| --- | --- | --- |
| Open reference-B `world`: Edit by default; Layers and viewport box selection show crisp outline and Q Transform gizmo; Preview removes overlays, restores authored camera and input. | Pending | Pending |
| Move box behind plane: solid visible edge and dim dashed hidden edge; select camera to see its frustum. | Pending | Pending |
| Rapid consecutive Q/W/E/R drags, T Local/World, Ctrl snap inversion, Shift precision; live readout, one Ctrl+Z per gesture and Esc cancellation without history. | Pending | Pending |
| RMB Fly: WASD/QE and Shift boost; release/blur stops movement; F frames box with comfortable inset. | Pending | Pending |
| Canvas2D: corner Shift, Alt and combined resize, mid-edge resize, exterior rotation, V pivot remains visually anchored and Ctrl+Z undoes the pair atomically. | Pending | Pending |
| With no Project, open Settings → Viewport: orbit/fly the demo; exercise Transform, Move, Rotate, Scale and Local/World; verify stable axes and full view-roll ring across camera angles. | Pending | Pending |
| Change size, thickness, opacity and pick tolerance; use Show hit regions to verify actual arrowhead body, planes, axis cubes and rings (not guide shafts or a Move/Scale center). Try zero and maximum tolerance, near-arrowhead and near-ring hits, shaft-only misses, hover/gesture agreement and a drag after an orbit. | Pending | Pending |
| Select bright/dark editable meshes and nested read-only mesh; inspect silhouette, bounds, Both, both colors, outline width, visible and occluded edges, aggregate parent bounds and flat planes; resize the Settings pane and verify usable preview. | Pending | Pending |
| Multi-select remains centroid World Move with clear restriction; prior tool restores on single selection; verify near-grazing handle disable, Local fallback and unchanged scene picking. | Pending | Pending |
| Keep a Stage and standalone Composition open, change preferences, switch tabs and verify native viewports update without document edits, camera resets or diagnostic hit regions. Restore defaults independently of Reset scene; restart the editor and verify persistence, no-Project startup and no changes to Play/Preview. | Pending | Pending |

Keep #695 and #688 open and #684 blocked until all automated gates and
both maintainer sign-offs are recorded.

### World3D ergonomics (#696)

The new editor-only mask has a second color attachment for the depth-tested
oriented selection bounds. It shares the existing depth replay and compositor
instead of introducing another Stage pass. The configurable default silhouette
colors are now orange (editable) and violet (read-only); the earlier pixel
counts above describe the original cyan/amber certification.

The isolated #696 Linux build passed 201 presentation cases (26,618
assertions), including 28 viewport-edit cases, and the OpenGL readback
verifier (109 assertions). The latter covers the new silhouette colors,
depth-tested bounds and the hidden-bounds toggle. The TypeScript preview
protocol tests and editor check suite also passed. The updated WebGL2 preview
passed the 1x and 2x Electron pixel witnesses, including live style updates,
Bounds/Both, hidden bounds, clipped hit-region visualization, rejection of
malformed appearance at the wire and native boundaries, and a 90-degree
Transform view-roll whose size and opacity changes defer until release.
The full gesture witness passed: Canvas2D and World3D delta p95 were
0.400 and 0.420 ms respectively (budget 5 ms); active native sampling p95
was 0.010 ms in both spaces (budget 1 ms). The production host hover witness
observed 120 samples and zero main-process IPC calls. Linux and Web C++
policy checks passed. The shader isolation test contaminated both source
and destination with all 12 editor program binaries, including the new
bounds program; no editor shaders survived runtime staging.
The exported reference-B runtime package also contained zero editor-only
shader entries. The full Electron gesture witness with the extracted package
passed, including the reference-B selection and LayoutSurface hover/Preview
clearance (824 changed monitor pixels). The editor-disabled Linux Release
player built successfully: its 60,725-line symbol listing contained zero
editor implementation matches, and the release build tree contained zero
editor shader binaries. Logs and the exported package are in the isolated worktree
under `build/reports/spatial-696/`.

The diagnostic draws a one-logical-pixel scanline union of clipped direct
triangles and the picker's padded edge capsules. At ordinary camera depth
it also samples the grazing-ring analytic capsule predicate. For depth-clipped
grazing capsules it displays the clipped ring triangles instead of scanning
the whole output. The diagnostic never contributes geometry to picking.

### Application-wide viewport settings (#698)

The Settings category and built-in preview consume the same existing native
style contract; #698 changes the editor renderer and user-preference schema,
not native geometry, picking or player code. The combined revision was
tested using the native binaries from integrated #696 (`f1f9acddc`), with
the current editor sources. The default values and ranges are unchanged.
Projection switching is retained; it explicitly resets the temporary scene.
The padding readout is nominal because the bridge does not expose actual
effective gizmo radius to the editor; native picking remains authoritative.

Automated evidence (software-rendered Xvfb, Linux):

- Editor check and build (including bundle-policy validation) passed. The
  complete editor suite passed 2,711 tests across 341 files (223 tests and
  15 files skipped); subsequent focused rerun passed the 25 Settings tests
  and the new disk-backed user-config round-trip test. The pooled-host test
  checks coalesced latest-style delivery to two resident Stage/Composition
  hosts including a retained off-screen host, without replacing iframes.
- Presentation suite: 201 cases, 26,618 assertions; native readback passed.
- Electron native pixel witness passed at 1x and 2x DPR (2x requires the
  documented 2400x1600 Xvfb screen so Chromium does not shrink the viewport).
- Reference-B gesture/IPC witness passed: Canvas/World delta p95
  0.415/0.935 ms; active sampling p95 0.015/0.015 ms; 120 coalesced hover
  samples and zero main-process IPC. Real monitor hover changed 824 pixels.
- Actual Settings controls in `certify-builtin-viewport.cjs`: no-Project
  native admission 638 ms; remount 507 ms; size slider changed 20,900 pixels;
  toggling diagnostic at the same size changed 40,150 pixels. Style changes
  and restore did not change the document revision/publication count.
  Native gestures, cancellation, orbit, speculative release ordering,
  concurrent Project host isolation, capability revocation and disposal
  passed. The concurrent Project witness checks isolation; the pooled-host
  test checks Stage/Composition propagation. The combined physical-display
  and packaged-editor checks still require final execution/sign-off.

Existing #696 release-player symbol/shader isolation and Feature Lab parity
evidence remains applicable to the unchanged native source; these expensive
build/export/benchmark gates were not repeated for the editor-only change.

#### Final combined packaged-editor qualification (#698, 2026-12-05)

The earlier separate propagation/isolation evidence above is now supplemented
by an actual packaged Linux editor witness on integrated production revision
`63f9e103a` (Twink v0.2.1, certified pin
`ede964ff3c47127c8c92ea1c131c4e4f43e1561e`). The additional changes are
certification-only: a real Settings/workbench witness and a correction to the
package-smoke preview request (use the issued capability URL, and explicitly
assert a tokenless index request returns 403). No production preview authority,
picker, preference defaults, or animation behavior was changed.

Reproduction on the Linux build host with the current CLI, Node-API addon and
optimized web-editor-preview already built:

```sh
NOVELTEA_AUTHORING_NODE_ADDON="$PWD/build/native-authoring-host/noveltea-authoring-node.node" \
NOVELTEA_CLI_PATH="$PWD/build/cli/linux/noveltea" pnpm -C editor run package
NOVELTEA_USER_CONFIG_ROOT="$(mktemp -d)" pnpm -C editor run package:smoke
node editor/scripts/certify-packaged-viewport-settings.mjs
```

The final package was produced through the normal distribution builder, including
bundle and resource verification. Packaged WASM matched the #704-certified build
byte for byte (SHA-256
`337517b88283b299e426a9d7548931976a81a027abab7337d5df75037e2c0b1e`).
The standard package smoke passed, including authenticated preview admission,
unauthenticated rejection and the production resource/native-tool checks.

The new witness drives the actual Settings tab (no injected React proof host),
opens a scratch copy of spatial-reference-b and a standalone World3D Composition,
and retains both native project hosts while changing the Settings sliders. It
observes the real MessageChannel requests and successful native acknowledgments,
distinguishes live and closed ports, checks host identity and document/reset/edit
command counts, verifies the demo-only tolerance diagnostic and fade, checks
authored Stage and Composition bytes, then switches tabs, verifies suspension or
release, closes Settings, and restarts the app with the same isolated on-disk
user preferences. All assertions passed, including startup restoration of size
120 and tolerance 25%. The harness uses a temporary NovelTea config root as well
as a temporary Electron profile and project; it does not substitute preference
stores or preview replies.

Affected integrated automated gates, on the same production source:

- Native presentation: 218 cases, 27,150 assertions passed; rebuilt native
  viewport readback verifier passed under Xvfb.
- Actual Electron/WASM Settings and native gesture witness passed (20,936 style,
  40,192 diagnostic and 33,838 transient tolerance pixels changed; hold, fade,
  rapid gestures, cancellation, native orbit, isolation, remount and disposal).
- Electron 1x and 2x pixel suites passed. Translucent ring samples: 1,873 and
  7,955 respectively, zero incorrectly blended pixels in both. Canvas
  parallax pivot left zero changed Preview pixels.
- Full optimized Stage delta/gesture/Composition and reference-B package
  witness passed: p95 Canvas/World delta 0.230/0.385 ms, active sampling
  0.010/0.010 ms; 360 pointer events, 120 coalesced hover samples, zero main
  IPC; 824 changed monitor-hover pixels. Existing documented transparent
  stacked World ownership limitation remains assigned to #684.
- Editor check (typecheck, formatting, lint, schemas) and build/bundle policy
  passed; full editor suite: 343 files, 2,717 tests passed, 15 files and
  223 tests skipped under their existing conditions.

Raw logs: `build/reports/spatial-698-final/` on the Linux build host; final
package identity `1.0.0-dev.63f9e103a0b0-linux-x64-63f9e103a0b0-20261205122019025`.
Feature Lab changes are not applicable to this editor-only certification.
No physical GPU/display result is inferred from software-rendered Xvfb.
Combined automated #698 qualification is complete; the maintainer's native
Linux and WSLg physical-display checklist remains mandatory on #695.
The final full Phase 2/Room and release-isolation gates remain with their
existing owning tickets; this witness does not waive or close #695, #688,
#684 or #687.

### Integrated #695 automated recertification (2026-12-05)

Certified clean production revision `20120bb10e7b33aa223c4fc4796696974b8e9ce1`
(`refactor/spatial-presentation`), including #696–#698 and the Twink v0.2.2
pin `63db875f21eae5373c6fdc9c6fe0d13705bcebc4`. No production code changed
for this recertification. The historical evidence above describes earlier
revisions; the results below supersede their automated gate results.
Raw logs and reports are in `build/reports/spatial-695-final/`.

**Fresh native and Electron witnesses.** The editor-enabled Linux Debug
presentation suite passed 218 cases (27,150 assertions), and the native
bgfx viewport readback verifier passed. The normal `linux-debug` build
rejected a stale shared vcpkg fingerprint; the existing private
`build/issue-694-linux` configuration regenerated and rebuilt successfully
with the current pin and editor viewport enabled. Linux and Web C++ policy
checks passed; clang-format 18.1.8 checked all 804 files. The optimized
`web-editor-preview` build was rebuilt with the same pin (WASM SHA-256
`6e9122bbc49f0b492ee6104505e9acf40fd9e2d93a581355d355fdd3300df901`).
Both actual Electron/WebGL2 pixel suites (1x and 2x) passed, with 1,873 and
7,955 translucent ring samples respectively and no incorrect blending.
The frozen Canvas parallax pivot left zero changed Preview pixels at either
scale. The no-Project Settings native witness passed, including two releases
before acknowledgement, cancellation, native orbit, remount, revocation and
isolation; style, diagnostic and tolerance witnesses changed 20,936,
40,192 and 33,838 pixels respectively.

The full optimized Stage delta, gesture, Composition and reference-B package
witness passed with overlays and hover active:

| Space | Delta p95 (ms) | Active sampling p95 (ms) |
| --- | ---: | ---: |
| Canvas2D | 0.225 | 0.010 |
| World3D | 0.355 | 0.010 |

Both meet the #669 limits (5 ms / 1 ms). The production host coalesced 360
pointer events into 120 samples with **zero main-process IPC**; the reference-B
monitor hover changed 824 pixels. The newly exported reference-B package has
15 entries and its extracted contents are byte-identical to the #698 fixture
used for this run. The existing transparent stacked World ownership limitation
remains assigned to #684, not silently certified as per-pixel ownership.

**Actual packaged editor.** A new distribution was built using the fresh
CLI and optimized WASM, with the previously certified native authoring addon
(`build/native-authoring-host/noveltea-authoring-node.node`); native authoring
code is unchanged. The packaged WASM hash matches the new preview build.
The standard package smoke passed (including token authorization/rejection,
resource and native-tool checks). The actual packaged Settings/workbench
witness passed with two resident project hosts, native style acknowledgements,
diagnostic isolation, unchanged authored files, persisted preferences across
restart, suspension and disposal. The first witness run timed out waiting
for restored Project admission during a concurrent benchmark compilation;
the isolated retry passed without changing code or timeouts. See
`packaged-settings.log` and `packaged-settings-retry.log`. Package identity:
`1.0.0-dev.20120bb10e7b-linux-x64-20120bb10e7b-20261205124150526`.

The full editor check/test result from #698 is reused: 343 test files passed,
15 skipped; 2,717 tests passed, 223 skipped. The editor, engine, preview,
test and CMake-module source trees are identical to the certified `74248a105`
revision; `git diff --exit-code 74248a105 20120bb10 -- editor engine apps tests cmake`
passes. The intervening changes are the root CMake Twink pin, certification/
architecture documentation and the migration benchmark script. The affected
native and packaged gates were rerun above, and the new distribution build
also reran its typecheck and bundle checks. This does not replace #706's full
downstream platform recertification of the updated dependency.

**Fresh release isolation.** The current Linux Release player was rebuilt
with `NOVELTEA_ENABLE_EDITOR_VIEWPORT:BOOL=OFF` and retains `.symtab`.
The 61,045-line `nm -C` listing contains zero concrete editor-overlay symbol
matches; the enabled positive controls contain 1,114 `ViewportEditOverlay::`
matches and 123 matching renderer symbols. The generic unconditional
`EngineTooling::set_focused_stage_overlay` tooling boundary is retained, not
counted as an implementation. Staged Release `runtime-assets` contain no
editor shader binaries. All twelve real editor binaries (six program pairs)
were copied into an isolated runtime source and destination; the actual
staging script removed all twelve destination binaries (`source-before=12`,
`dest-before=12`, `dest-after=0`). The first staging invocation omitted the
stamp argument; the corrected invocation recontaminated the destination
and passed. The fresh CLI's actual exported `reference-b.ntpkg` ZIP contains
zero editor shader entries; SHA-256
`dabb97302f5f2ea529b489edc3afe05fd5caa1a0757dc72a8678a829fe634c44`.

**Fresh #653 counter parity.** The editor-disabled private Linux Debug
benchmark build and current CLI completed all four static/active ×
clean/diagnostic reports (300 frames × three repeats per report, 3,600
measured frames total). The `spatial-662-candidate-final` baseline and
current manifests match in pinned Feature Lab tree, 1280×720 viewport,
fixed-step clock, workload settings and both package SHA-256 digests.
All 900 static and all 900 active diagnostic frames, checked per trial
using the counter minimum, maximum and 300 snapshots, match exactly:

| Workload | Spatial passes | Color allocations | Depth allocations | Merges | Unchanged structure/batch rebuilds |
| --- | ---: | ---: | ---: | ---: | ---: |
| Static (baseline and candidate) | 4 | 1 | 0 | 0 | 0 / 0 |
| Active (baseline and candidate) | 4 | 1 | 0 | 0 | 0 / 0 |

The native viewport readback also passed the ordinary Preview no-allocation
assertions. The benchmark reports identify the clean current production
revision. See `benchmark-full/manifest.json`, all four JSON reports and
`counter-parity.log` in the evidence directory. Software-rendered frame
medians/p95 (ms) are recorded for reproducibility, not hardware GPU timing
qualification:

| Workload/profile | Baseline median/p95 | Candidate median/p95 |
| --- | ---: | ---: |
| Static clean | 58.81 / 92.74 | 56.55 / 90.01 |
| Static diagnostic | 58.81 / 93.13 | 56.43 / 90.02 |
| Active clean | 58.94 / 92.54 | 56.87 / 90.45 |
| Active diagnostic | 58.98 / 92.43 | 56.78 / 90.26 |

**Disposition.** All automated #695 gates pass on the integrated revision
(fresh or explicitly reused as documented above). The revised physical-display
checklist remains pending for the repository maintainer on native Linux and
WSLg; the earlier display feedback predates the final #696–#698 ergonomics.
Headless Xvfb and software WebGL2 results are not physical display acceptance.
Do not close #695/#688 or unblock #684 until both sign-offs are recorded.


### Follow-up physical-display refinements (pending renewed sign-off)

The maintainer requested shared Canvas2D gizmo preferences, a second native
Settings example, repeated rotation sweep visualization, stable angle-independent gizmo visibility, removal of Move/Scale center
handles, and RMB gesture cancellation. The earlier experimental angle-based
Twink fades were removed after maintainer visual feedback.
Check the independent Canvas2D and World3D Settings modes; each example should
use its own preferences without changing authored project data. Exercise
complete positive and negative revolutions (the sweep starts a fresh turn
without losing accumulated rotation), orbit around the selected object (arrows stay visible, axis rings remain
semicircles, and unsafe axes are non-interactive), and cancel an active left-button
transform/resize/pivot/marquee via RMB in both button-release orders.
Idle RMB Fly must remain available. The previous #695 certification applies
to its recorded revision, not automatically to these new production changes.

### Final visual-pass automated recertification

Production revision `a8c265fb509f8a66d58b49867a2f3da4634e5d26`:
independent viewport style profiles, fixed-size weak-perspective gizmos,
scene-projected constrained translation, persistent workspace cameras and
Twink SmoothDamp wheel zoom. The certification follow-up changes only test
witnesses and this ledger, not production behavior. Raw logs are under
`build/reports/spatial-695-visual-final/` on the dev-nt host.

- Fresh editor-enabled Linux Debug build in `build/issue-695-visual-linux`:
  presentation suite 220 cases / 62,061 assertions; native bgfx readback
  verifier passed under Xvfb. Linux and Web C++ policy and pinned clang-format
  checks passed (805 files). The first native configuration omitted the player
  target required by the dependency policy; reconfiguring with the target
  enabled resolved this without bypassing the policy.
- Optimized Web preview WASM SHA-256:
  `d241e8456fc550be46674d1226200b372e68385c68ed1a8b0da5c583cfb6c017`.
  Actual Electron/WebGL2 pixel suites at 1x and 2x passed, including 1,282
  and 5,162 ring opacity samples respectively with zero incorrect blends,
  exact centered Canvas and exterior World outline widths, eight readable
  resize markers, stable geometry, camera retention and zero changed pixels
  after paired-pivot Preview clearance. The 100-degree perspective witness
  measured colored arc reaches of 94.365 and 94.034 logical pixels inside
  the fixed 102-pixel view ring.
- Stage/Composition/reference-B delta and host-hover certification passed.
  Native delta p95 Canvas/World 0.195/0.255 ms (budget 5 ms); active gesture
  sampling p95 0.005/0.005 ms (budget 1 ms). 360 events coalesced to 120 hover
  samples, zero main-process IPC. Reference-B exported again; monitor hover
  changed 824 pixels. The existing transparent stacked-output ownership
  limitation remains assigned to #684.
- Dedicated wheel and translation witnesses from the same production code
  passed (logs `viewport-smooth-zoom/pixels.log` and
  `viewport-translation-tracking/tracking.log`). Reversing the wheel burst
  restored the original pixels in both spaces; perspective translation
  tracking error was 0.000058 px (XY) and 0.000005 px (X).
- Standalone Settings witness and actual packaged Settings/workbench witness
  passed, including independent profiles, native style acknowledgments,
  retained camera/selection and demo state, unchanged project files, diagnostic
  isolation, persisted preferences and suspension/disposal. New package
  `1.0.0-dev.a8c265fb509f-linux-x64-a8c265fb509f-20261206011700966`.
  The standard package smoke initially timed out at an interactive desktop
  keyring prompt; the retry with `CI=1 XDG_CURRENT_DESKTOP=none
  DESKTOP_SESSION=none` passed all checks, including authenticated preview
  and unauthenticated 403.
- Full editor tests: 343 files / 2,721 tests passed, 15 files / 224 tests
  skipped by configuration. Editor check passed again after witness changes.

Witness corrections: the orthographic test's 36 px motion corresponds to
1.2 units at a 300 px viewport and 10-unit vertical size; update snap/fine
expectations accordingly. Sample the compact arrowhead at its current
36 px radius. Match the current persisted size maximum (200). Exclude the
actual DOM diagnostic banner from selection-color counts, wait for the
second orbit's rendered frame before comparing stability, and reset the
retained camera before using reference-B's authored-view coordinates.
The acceptance budgets and production code are unchanged.

Reuse the earlier #653 matched-host runtime counters and release-player
symbol/shader/export isolation evidence recorded above: production changes
since that run are editor-preview, editor UI and gated editor shader
changes, not ordinary player rendering, authoring package export, runtime
shader staging or player configuration. The new native readback also
rechecks Preview isolation.

**Physical disposition:** the maintainer visually approved the final
viewport interaction refinements and requested this recertification and
closure. This is evidence of the visual pass, not a completed platform
matrix: no exact native Linux and WSLg physical checklist results with OS,
backend and scaling were supplied, nor an explicit waiver of either
environment. The dev-nt build host is WSL2; Xvfb/SwiftShader results do not
constitute physical-display testing. All affected automated gates are now
complete. The physical checklist remains the only outstanding #695 gate;
do not mark it passed or close the issue on inferred platform evidence.

### Maintainer acceptance and closure

Following the final automated recertification and iterative visual approval,
the maintainer explicitly directed closure of #695 as complete and closure
of #688 if its implementation was complete. This supersedes the pending
physical gate disposition above: the remaining platform-specific manual
checklist is waived for these issues, not represented as executed or passed.
Native Linux and WSLg physical results are not independently certified.
All required implementation slices (#690–#694 and #696–#698) are closed;
#699 remains an explicitly deferred enhancement. #695 and #688 may close,
and #684 may proceed, retaining its documented Room ownership limitations
and its own cutover and certification requirements. The final automated
production revision is unchanged (`a8c265fb5`, evidence commit `39a53827b`).
