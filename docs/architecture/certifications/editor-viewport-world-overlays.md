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

The orthographic grid fixture keeps its footprint constant while the camera
is moved to heights 5, 45, and 85. At 1× scale the summed RGB differences
from the unadorned frame were 2,449,732, 1,260,206, and 0 respectively.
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
  grep -E 'set_editor_world_overlays|draw_editor_world_outline|submit_editor_outline|submit_editor_grid|draw_editor_gizmos|EditorWorldOverlayFrame|EditorGizmo'
find build/linux-release -type f \( -name 'editor_outline*.bin' -o -name 'editor_grid*.bin' -o -name 'editor_world_solid*.bin' -o -name 'editor_gizmo*.bin' \)
```

The final two commands should produce no matches. This gate is in addition
to the native counter-delta checks for Preview and grid-only Edit.
