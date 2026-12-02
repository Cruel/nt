# Spatial reference fixtures (#662)

The tracked ordinary Project trees are `tests/projects/spatial-reference-a`
and `tests/projects/spatial-reference-b`, including deterministic 8×8 RGB
texture assets. The reproduction script operates on isolated copies using the
headless native CLI without daemon reuse; it does not modify the tracked
Project trees. A second entrypoint in each Project exercises the
alternate authored camera or presentation-only staged Scene.

Build the native CLI with an exact compiler identity and build a Debug player.
On Linux, from the repository root:

```sh
python3 scripts/spatial-reference-fixtures.py package \
  --output build/reports/spatial-reference --cli build/cli/linux/noveltea
python3 scripts/spatial-reference-fixtures.py readback \
  --output build/reports/spatial-reference
xvfb-run -a python3 scripts/spatial-reference-fixtures.py capture \
  --output build/reports/spatial-reference \
  --player build/linux-debug/apps/player/noveltea-player
python3 scripts/spatial-reference-fixtures.py verify \
  --output build/reports/spatial-reference
```

The four phases independently export packages, inspect archive contents and
hashes, run the real player, and check its 1280×720 PPM readbacks. The Debug
player smoke capture uses a fixed 1/60-second clock and requests a screenshot
at frame 120. Interactive variants inject scheduled SDL mouse events through
the ordinary input routing path and record the actual SDL cursor visibility.
Each visual witness checks every pixel in a 5×5 interior region,
with a per-channel tolerance of 12 and an attributable failure message.

* A: near/far Canvas layers, two nested Composition instances, and a flattened
  grid group with an engine-2d tint Material.
* A-pan: the same Composition content mounted with a different authored camera
  position and zoom; interior and vacated-edge samples witness parallax.
* A-click: click the first Composition's Input Region to navigate to the Room
  with the alternate camera, then check the same panned and zoomed pixels.
* A-dolly: queue twenty camera translations on the same mounted Stage; far and
  near pixels separate by the expected parallax displacement.
* B: textured primitive meshes, foreground Canvas, rear/front billboard depth
  ordering, and an angled RmlUi LayoutSurface with an engine-2d tint Material.
* B-staged: the same hybrid Room staged by a Scene, with a Screen UI text
  background sample that distinguishes it from exploration.
* B-cross and B-cross-staged: queue twenty translations of the same rear
  billboard occurrence through the box depth, then check that the green
  sprite replaces the previously occluding red box at the sampled pixel.
  The second variant retains the staged Scene dialogue.
* B-hover, B-click and B-leave: the angled panel changes color on hover,
  click and the authored `pointer_leave` event, respectively. The checks also
  require the SDL cursor to be hidden on hover/click and restored on leave.
* B-front and B-occluded: both billboard Input Regions offer the same authored
  Interaction; only clicking the visible billboard mounts the magenta Screen
  UI marker. The opaque box has no Input Region. The foreground Canvas output
  is explicitly non-interactive so its full viewport does not block World input.

The complete ten-variant Linux/Xvfb run passed all ten package readbacks,
55 pixel-region witnesses and three SDL cursor-visibility assertions. Reports
are in `build/reports/spatial-reference-662-interactive-final/`. The native
quad-batching smoke and report tests also passed on the updated build.

The three dynamic variants also passed independent package readback, sixteen
pixel regions and three complete command schedules on Linux/Xvfb. Reports
are in `build/reports/spatial-662-dynamic/`. Their Debug-only driver queues
the normal RuntimeCommandGateway desired Stage Node transform; it does not
modify renderer state or add public authoring animation APIs. The zoom
witness remains an alternate authored camera; the live pan and depth crossing
use the same mounted occurrences.

The reverse Stage-to-family projection and the family-based mandatory visual
resource fallback have been deleted. Mounted Stage Visuals supply motion
readiness and Sprite track dependencies; finite Sprite Material operations
resolve mounted applications, including lowered authoring scopes, rather than
searching legacy families at transition admission. Semantic Hotspot selection
matches the admitted Region and its stable occurrence identity. The runtime
publication contract now excludes Background, Camera, Actor, Interactable, Prop
and Environment family fields. These authoring inputs are confined to transient
Room lowering drafts. Mounted semantic bindings identify subjects for motion,
gestures, checkpoint activity and hotspot resource preparation; camera effects
sample the mounted Camera geometry. The historical transition suite now runs
against the Stage backends, including finite motion endpoints and transient
Sprite playback controls. Both legacy backends and their test-only family snapshot and operation
scaffolding have been deleted. Historical presentation tests now use Room
lowering and real Stage realization, including same-revision resource
replacement, hidden Animation clocks and visual-alpha input. Run the complete
acceptance matrix and matched-host performance comparison before closing #662.

## Initial performance rerun

The pinned baseline script completed all twelve candidate trials on Linux/Xvfb
using the pinned FFmpeg bundle. The candidate median of three clean trial
p50/p95 frame-wall times was 59.17/91.86 ms (static) and 58.82/93.00 ms
(active), versus the pinned 59.14/92.25 and 59.03/92.25 ms respectively.
Diagnostic samples recorded four spatial passes, one color allocation, zero
depth allocations, zero merged quads, and zero unchanged structure and batch
rebuilds in all three diagnostic trials of each workload. Reports are in
`build/reports/spatial-662-candidate-pinned/`. This was a dirty development
build and some reference-fixture checks overlapped the run; repeat on the
final committed candidate without concurrent workloads before certifying
performance parity.
