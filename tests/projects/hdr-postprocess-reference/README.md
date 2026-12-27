# HDR and Postprocess Reference

Permanent integration Project for internal HDR and Stage Output postprocessing (#974, parent #957).
Feature Lab stays the regression baseline and does not depend on it.

## Assets

`generate-assets.py` makes the PNG images, the unlit Model and their records. Add `--check` to compare
the committed bytes without writing. Fox and Seed-san come from the
[pinned model corpus](../../assets/README.md) and are ignored by Git. Before opening the Project, run
from the repository root:

```sh
python3 scripts/fetch-test-models.py fox seed-san \
  --materialize tests/projects/hdr-postprocess-reference/assets/models
```

Credits are in `support/licenses/`.

## Rooms

Every Camera frames 1280×720. The World Camera is orthographic at 80 px/m, centered on the origin.
Coordinates below are pixels from the top left.

Capture `night-street` at 0, 500 and 1000 ms and the other Rooms at 0 and 1000 ms.

### Night street

A transparent HDR Canvas with bloom and the ACES curve, over the SDR Canvas `street-wall`.

- **Emission Masks:** both signs share one artwork and one packed mask. Channel `r` lights the left
  sign's pink tubes, channel `g` the right sign's cyan lamp. Every other part keeps its unlit color.
- **Deformation:** the left sign sways furthest at 500 ms. Its light moves with the artwork.
- **Emission after the matrix:** at (820, 60) red becomes glowing green and blue becomes black, which
  cannot emit.
- **Animation:** the tube at (1040, 80) matches its unlit twin below at 0 ms and glows green at 1000 ms.
- **Flattened blur:** "OPEN LATE" is one blurred group. It glows, Stage Text included.
- **Occlusion:** the lamp post hides the middle of the blue tube. Only the ends glow.
- **Backdrops:** the neutral halo leaves the white wall white and lightens brick and black. The red halo
  tints all three.

### Courtyard

An HDR World with bloom and one tint pass, under an SDR Canvas.

- **World:** PBR Fox, MToon Seed-san, two unlit panels, a billboard, a Mesh with Compositing emission, a
  PBR ember, a diegetic notice and Stage Text.
- **Shared Camera:** `detail-camera` feeds an SDR and a transparent HDR surface. The upper monitor shows
  exact authored pink, the lower one glows. The SDR feed also appears on a screen in the World.
- **Live mask:** the yellow stencil is cut by the alpha of the finished HDR feed, halo included.
- **Portrait:** SDR and exact. No World light, curve or bloom reaches it.
- **Saved scopes:** inspecting `world-grade` turns the picture green but leaves the interface white.
  `screen-grade` then turns everything red, interface included. `clear-grades` removes both.

### Galleries

Two HDR Canvases with bloom and four passes each. Both paint the same `#a08040` swatch.

- **Order:** Amber rolls red, green and blue, then tints. Cobalt tints, then rolls. The swatch becomes
  about (64, 80, 32) in Amber and (16, 160, 64) in Cobalt.
- **Repeated pass and clocks:** `clock-tick` runs twice. The white tick follows the gameplay clock, the
  green one the unscaled clock. Each moves 160 px per second from the left edge. They are mirrored at
  the top and bottom, because the vertical source UV of a pass depends on the graphics backend.
- **Dynamic input:** the roll reads the Global Property `roll-amount`. Inspecting `roll-off` leaves only
  the tint.
- **Transitions:** Amber fades to Cobalt and Cobalt dissolves to Amber, in 2 seconds each. Both sides
  stay fully processed, with their own tick positions.

## Checks

`tests/native_cli/spatial_hdr_postprocess_reference.py` owns the regions and the expected values, which
it computes from the authored colors. It works on copies, so it never changes this Project:

```sh
xvfb-run -a python3 tests/native_cli/spatial_hdr_postprocess_reference.py \
  --cli <native-cli> --player <linux-debug-player> --output <new-report-directory>
```

It validates the Project, captures each Room, repeats captures with bloom, HDR or the roll removed, and
checks the rejections below. With `--player` it also packages the Project and plays it from cold starts.
Leave `--player` out for the captures alone. `report.json` lists every check and capture hash.

The live runs also check that Save changes no pixel, Load restores both grades, Rollback and a skipped
transition land on a processed Room, and Replay repeats a committed emission strength.

`spatial_hdr_postprocess_reference_wasm.py` compares the native CLI with the Editor's WebGL2 preview:

```sh
python3 tests/native_cli/spatial_hdr_postprocess_reference_wasm.py \
  --cli <native-cli> --preparation <noveltea-focused-preparation-certify> \
  --web <built-web-editor-preview> --output <new-report-directory>
```

It starts its own displays with `xvfb-run`. It compares each region within 3/255 for 99.5% of its pixels,
shows all five inspection modes, and draws again with WebGL2's float targets hidden to force the SDR
fallback. The Fox is reported but not enforced, because the two software renderers filter its texture
differently with or without HDR.

For a single picture, use `noveltea render room <room> --time-ms <time>`.

## Playing it by hand

The exits lead from the street to the courtyard, Amber, Cobalt and back. In the editor's Play or a
player, check what captures cannot show:

1. In the courtyard, inspect `world-grade`, `screen-grade` and `clear-grades` in turn.
2. In a gallery, pause: the white tick stops and the green one keeps moving.
3. Leave for the other gallery and skip the transition halfway. The finished Room appears without a
   flash of an unprocessed picture.
4. Save in a gallery, change `roll-amount` and load: the old colors return and both ticks restart.

In the Stage preview of `night-street`, step through Final, Bloom Threshold, Bloom and HDR Intensity.
No Postprocess is disabled there, because the output has no passes. It works in a gallery.

## Fallback, capacity and retained pictures

Invalid content exists only in the driver's disposable copies:

| Case | Expected |
| --- | --- |
| Fifth pass | Validation: at most 4 items |
| Bloom on an SDR output | Validation: "Bloom requires an HDR output" |
| Custom Material without HDR certification | Validation: `spatial.hdr_incompatible_material` |
| Four extra 4096×4096 HDR outputs | Render: `stage.effect_memory_capacity`, with demand, limit and contributors |

A missing HDR capability and a pass that fails while playing cannot be authored. Tests force them:

```sh
xvfb-run -a -s "-screen 0 1280x1024x24 -noreset" \
  build/linux-debug/tests/noveltea_render_backend_tests "Finished Stage images are stacked*"
xvfb-run -a -s "-screen 0 1280x1024x24 -noreset" \
  build/linux-debug/tests/noveltea_render_backend_tests "Two processed Room endpoints*"
```

The first covers the SDR fallback with its single `stage.hdr_fallback` warning, and the retained picture
with matching input. The second covers the view and memory budget of two endpoints.
