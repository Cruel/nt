# GPU Simulation Reference

Permanent integration Project for Simulation Surfaces, Particle Emitters, curve and gradient parameters
and Spatial Impulses (#1018, parent #1004). Feature Lab stays the regression baseline and does not
depend on it.

`generate-assets.py` makes the masks, the flipbook and their records. Add `--check` to compare the
committed bytes without writing.

## Rooms

Every Camera frames 1280×720. Every field and emitter starts from its `prewarmSteps`, so a capture shows
the same picture at any `--time-ms`.

### Tide pools

- **Isolation and exports:** two instances of the `puddle` Composition show the same water. Each export
  is shown again beside them, once `nearest` and once `linear`. The shore outside the mask stays dry.
- **Chain:** the wake field reads the left pool through its export and follows the unscaled clock.
- **Clocks:** three bars grow by one pixel per step: gameplay, unscaled and `timeScale: 0`.
- **Impulses:** the gray tub ripples under the pointer, on `i` and from a Scene. The trail next to it
  keeps the path of the pointer and slowly fades.

### Rain yard

- **Masks:** one Material with three emission masks: left half, empty and one open sixteenth.
- **Collision:** the left rain bounces on the floor, the right rain dies there.
- **Counted dots:** the custom process and draw shaders show one dot per particle, colored by age and
  lifetime in seconds. Four appear at mount. `b` adds three, a Scene adds two or five.

### Lantern hall

- **Springs:** four bars on `ReactiveSpring`s, moved by a Controller, a Scene, the pointer and two
  separate drivers.
- **Lookup tables:** a flipbook frame, a gradient with a hard stop and a size curve.

### Forge

An HDR World with stretched sparks and bloom, beside the counted dots.

The bar at the top of the rain yard and the lantern hall belongs to `tower`, a Stage both Rooms mount in
the same slot. It keeps counting while you walk between them.

## Checks

`tests/native_cli/spatial_gpu_simulation_reference.py` owns the regions and the expected values. It works
on copies, so it never changes this Project:

```sh
xvfb-run -a python3 tests/native_cli/spatial_gpu_simulation_reference.py \
  --cli <native-cli> --player <linux-debug-player> --output <new-report-directory>
```

It validates the Project, captures each Room, prewarms single Materials with
`noveltea render material --prewarm`, repeats captures with parts removed and checks the rejections
below. With `--player` it also plays packages with input: pause, Save, Load, Rollback, Semantic Skip,
transitions, impulses and spring kicks. Leave `--player` out for the captures alone.

`spatial_gpu_simulation_reference_wasm.py` compares the CLI with the Editor's WebGL2 preview:

```sh
python3 tests/native_cli/spatial_gpu_simulation_reference_wasm.py \
  --cli <native-cli> --preparation <noveltea-focused-preparation-certify> \
  --web <built-web-editor-preview> --output <new-report-directory>
```

It compares each region within 3/255 for 99.5% of its pixels. Two cases cannot match exactly:

- The pools feed one `linear` reader, so they are half floats, which devices round differently. Parity uses
  copies with `nearest` readers. The half-float shots keep the authored ones.
- A few drops bounce one step apart. `bounce-low` is compared by the area it covers, and its pixel
  difference is only reported.

It also draws every Stage with full-float targets hidden, which forces `RGBA16F`, and two Stages with all
float targets hidden. Those show zero fields, no particles and one warning.

## Playing it by hand

1. In the tide pools, stroke one pool. The other stays as it is, and the export and the wake follow.
2. Pause: the gameplay bar stops and the unscaled bar goes on.
3. Save, press `i` and load: the tub is still and the bars restart at 60.
4. Walk to the rain yard. The outgoing bars hold still during the dissolve.
5. In the lantern hall, press `k` or `o`, or stroke the third lantern. They swing and settle.

## Rejections

Invalid content exists only in the driver's disposable copies:

| Case | Expected |
| --- | --- |
| A field that reads itself | Validation: the cycle is rejected |
| A seventeenth field or emitter | Render: `stage.simulation_pool_capacity` |
| More than 64 steps in one frame | Render: `stage.simulation_view_capacity` |
| More than 768 MiB of surfaces | Render: `stage.effect_memory_capacity`, with demand, limit and contributors |

A Load and a Room transition hold the fields of both Rooms for a moment. Keep a Room at eight or fewer to
leave space for them.

A failure after the steps were submitted cannot be authored. A test forces it:

```sh
xvfb-run -a -s "-screen 0 1280x1024x24 -noreset" \
  build/linux-debug/tests/noveltea_render_backend_tests "A late Stage failure retries*"
```
