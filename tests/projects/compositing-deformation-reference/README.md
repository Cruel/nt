# Compositing and Deformation Reference

Permanent Visual Compositing and Grid Deformation integration fixture (#923, parent #905),
separate from Feature Lab and the future integrated diorama.
`python3 tests/projects/compositing-deformation-reference/generate-assets.py --check`
verifies the deterministic PNG assets and asset records without editing them.

## Witnesses and Named Shots

All cameras target `1280×720` with locale `en`. World 3D uses the same orthographic scale
(`verticalSize: 9`, 80 px/m, frame center origin) as Lighting Reference. Canvas 2D uses
top-left logical coordinates (`[0, 1280] × [0, 720]`).

| Shot (Room / Stage) | Space | Sample times (ms) | What it exercises |
| --- | --- | --- | --- |
| `room:character-rig` | Canvas 2D | `0, 500, 1000, 1500` | Four-slot `weightedTransform` (`character-weights`: R brow, G cheek, B lip, A jaw), breathing `expand` (`torso`), hair `sway` (`hair`), inspectable packed mask cards (`r`, `g`, `b`, `a`) and raw panels, artwork-space cheek blush (`multiply` + G mask), deterministic scrub (`rig-face-motion`, `rig-breath-motion`), and stable undeformed `inputRegion` hit on `rig-root` (`inspect-rig`). |
| `room:window-environment` | Canvas 2D | `0, 500, 1000, 1500` | Children-only `clip` (`window-clip`) with sibling `window-frame`, Canvas `wave` rain, packed G continuous mask, offset inverted A hole mask, B threshold checker mask, all four Blend Modes (`normal`, `add`, `screen`, `multiply`) over `backdrop-checker`, nested `flatten` groups with `colorMatrix` grading (identity alpha row) and animated `blurRadius` (`0 → 12 → 0`), local self-excluding surface output (`local-feed`), shared sibling surface output (`producer:feed`) on two monitors (normal and `flipX: true`), and a live Visual Mask (`monitor-mask-live`). |
| `room:window-environment-b` | Canvas 2D | `0` | Same `window-environment` Stage mounted with `monitor-producer-b` under sibling slot `producer`. Exposes stale feeds when transitioning from Room A to Room B. |
| `stage:window-environment` | Canvas 2D | `0` | Standalone missing-context preview with no `producer` sibling mount; verifies nonblocking placeholder/diagnostic behavior without revealing unmasked content. |
| `room:world-fabric-foliage` | World 3D | `0, 500, 1000` | Unlit blended non-caster foliage (`sway`, `transparent: true`, `castShadows: false`), lit PBR planes (`bend`, `wave`, `displacementMap`), pointer-driven `interactiveRipple` viewed by main `camera` and `detail-camera` (`pip-monitor`), edge-adjacent `edge-sway` culling check, three shadow-casting lights (1 directional + 2 spot), and worst-case `mtoon-outlined` plane (`alphaMode: blend`, `weightedTransform`, `packed-mask` G, outline, 3 shadow maps). |

### All seven deformation behaviors

1. `sway` — `character-rig/hair`, `world-fabric-foliage/foliage-unlit`, `world-fabric-foliage/edge-sway`
2. `weightedTransform` — `character-rig/face`, `world-fabric-foliage/mtoon-worst-case`
3. `expand` — `character-rig/torso`
4. `wave` — `window-environment/window-rain`, `world-fabric-foliage/fabric-wave`
5. `bend` — `world-fabric-foliage/fabric-bend`
6. `displacementMap` — `world-fabric-foliage/fabric-displacement`
7. `interactiveRipple` — `world-fabric-foliage/ripple-plane`

## Asymmetric Corner Markers & Flip/Stale-Feed Detection

Both `feed-source-a` (warm amber, bold **A**) and `feed-source-b` (cool blue, bold **B**)
encode four distinct corner markers:

- Top-Left: solid red square with white inner notch
- Top-Right: solid green right triangle
- Bottom-Left: solid blue diamond
- Bottom-Right: solid yellow twin vertical bars

On `monitor-shared-1` (`flipX: false`), red is top-left and blue is bottom-left. A vertical
flip swaps red/green with blue/yellow. On `monitor-shared-2` (`flipX: true`), green is
top-left and red is top-right. Switching from `window-environment` to
`window-environment-b` must change the center band from warm (A) to cool (B) across both
monitors and the live Visual Mask.

## Fixed Comparison Regions

`tests/native_cli/spatial_compositing_deformation_reference.py` owns the canonical region
rectangles (`REGIONS`) and independent semantic checks (`semantic_checks`). For #924 Web/native
parity, use the Lighting Reference region rule: at least `99.5%` of pixels in every fixed
region within `3/255` per channel, plus independent binary invariants (no clip exterior
leakage, non-empty corner markers, motion delta between sample times, Room A vs Room B change).

## Inspectable Content Channels

Without requiring #922 viewport inspection overlays, this Project displays raw and isolated
content directly:

- `character-rig`: `mask-card-r/g/b/a`, `mask-raw-panel`, `weights-raw-panel`,
  `cutout-preview-panel`, and undeformed `rig-root` bounds (`380, 100, 520×520`).
- `window-environment`: side-by-side blend swatches, clipped exterior margins, nested groups,
  and `monitor-shared-1`/`monitor-shared-2`/`monitor-mask-live`.
- `world-fabric-foliage`: separate planes per behavior plus `pip-monitor` showing
  `detail-camera`.

## Controls & Lifecycle Scenarios

Navigation exits connect all Rooms for live player validation:

- `character-rig` → `next` → `window-environment` → `source-b` → `window-environment-b`
- `window-environment` → `next` → `world-fabric-foliage` → `next` → `character-rig`

For #924 live lifecycle checks:

- **Deterministic scrub & pause clocks:** verify `timeMs` samples `0, 500, 1000, 1500` on
  `character-rig` (`rig-face-motion`, `rig-breath-motion`, `hair` sway) and `window-environment`
  (`env-blur-pulse` radius `0 → 12 → 0`). Confirm gameplay pause freezes gameplay-clock motion.
- **Stable undeformed picking:** send pointer hits inside and near deformed edges of
  `rig-root` (`380..900, 100..620`) and confirm `inspect-rig` resolves to the undeformed rect.
- **Multi-camera pointer response:** move the pointer across `ripple-plane` in
  `world-fabric-foliage` and verify matching ripple phase/center in both main camera and
  `pip-monitor`.
- **Two-Room source change:** enter `window-environment`, record `monitor-shared-1/2`, then
  follow `source-b` to `window-environment-b` and confirm no stale Room A pixels persist.
- **Resource observations (#924):** record peak effect/feed bytes against the 256 MiB ceiling,
  lease and view high-water marks across animated blur (`0 → 12`), resize, and Room transition.
  Confirm zero unused effect/float/depth targets on ordinary 2D baseline.

## Commands

Validate Project admission and dependency closure:

```sh
build/cli/linux/noveltea validate \
  --project tests/projects/compositing-deformation-reference --json
```

Run independent oracle unit tests (no GPU required) and native CLI readback under Xvfb:

```sh
python3 -m unittest discover -s tests/native_cli \
  -p spatial_compositing_deformation_reference.py
xvfb-run -a python3 tests/native_cli/spatial_compositing_deformation_reference.py \
  --cli build/cli/linux/noveltea --output build/reports/comp-deform-native
```

Verify deterministic assets:

```sh
python3 tests/projects/compositing-deformation-reference/generate-assets.py --check
```

Run native vs. Editor WebGL2/WASM parity, `#922` viewport inspection, and maximum-grid
(`254×254`, `255×254`, `255×255` rejection) certification under Xvfb:

```sh
xvfb-run -a python3 tests/native_cli/spatial_compositing_deformation_reference_wasm.py \
  --cli build/cli/linux/noveltea \
  --preparation build/linux-debug/tools/editor_tool/noveltea-focused-preparation-certify \
  --web build/web-editor-preview/apps/editor_preview \
  --output build/reports/comp-deform-wasm
```

Run live Debug player six-axis playback (motion, pause clocks, undeformed picking,
Room A→B source change, passive Save/Load/Rollback, Semantic Skip, recorded controller Replay,
and multi-camera pointer ripple). The harness adds a skippable hair swing and a controller to
a temporary copy of the rig. It compares the skipped pose to natural completion and the replayed
pose to the recorded commit after checking the pre-commit save.

```sh
xvfb-run -a python3 tests/native_cli/spatial_compositing_deformation_reference_player.py \
  --cli build/cli/linux/noveltea \
  --player build/linux-debug/apps/player/noveltea-player \
  --output build/reports/comp-deform-player
```
