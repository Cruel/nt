# Lighting Reference

Permanent Lighting & Materials integration fixture (#805), separate from Feature Lab.
The source asset generator uses the existing deterministic Model Reference glTF/PNG
helpers; `python3 tests/projects/lighting-reference/generate-assets.py --check`
verifies the committed bytes without editing them.

The authored orthographic cameras fix the readback scale to 80 pixels/metre at
1280×720. The five named witnesses are `pbr`, `toon`, `shadows`,
`unlit-isolation`, and `six-axis`. The PBR tiles isolate texture channels,
generated/authored tangents, emission and alpha behavior. The toon Stage pairs
a stylized box with an animated custom Mesh material and an occurrence-level
Model texture override. The shadow Stage uses three distinct shadow maps and
two cameras. The isolation Room also mounts the lit PBR Stage. The day/night
Rooms resolve the same Stage differently, bind a Composition lantern, and
contain a disposable flicker Controller (`c` commits the desired light).
The `light-motion` Scene provides an authored finite commit cue. The overflow
Stage has a visibly distinct ninth direct light that must not contribute.

Run the independent oracle tests, followed by native rendering under Xvfb:

```sh
python3 -m unittest discover -s tests/native_cli -p spatial_lighting_reference.py
xvfb-run -a python3 tests/native_cli/spatial_lighting_reference.py \
  --cli <native-cli> --output <new-report-directory>
```

For actual Editor WebGL2/WASM parity, build the native CLI, native focused
preparation executable and web-editor-preview from the same revision:

```sh
xvfb-run -a python3 tests/native_cli/spatial_lighting_reference_wasm.py \
  --cli <native-cli> --preparation <noveltea-focused-preparation-certify> \
  --web <built-web-editor-preview> --output <new-report-directory>
```

Both paths require the independent semantic assertions. The Web comparator
also requires at least 99.5% of pixels within each fixed subregion to match
within 3/255 in every channel. It records capture hashes, renderer metadata,
revision and fixture digests. Native counterfactuals change one cast/receive
flag at a time on a disposable Project and compare the ninth-light exclusion,
stacked Stage isolation and day/night resolve. A static rendering pass does
not certify live playback, Save/Load, Rollback, Semantic Skip, Replay or Pause.

For the live runtime witnesses, use the Debug player from the same candidate:

```sh
xvfb-run -a python3 tests/native_cli/spatial_lighting_reference_player.py \
  --cli <native-cli> --player <linux-debug-player> --output <new-report-directory>
```

The driver exports disposable copies with Room and Scene entrypoints and
uses real player commands and the Debug-only read-only lighting observer.
It retains the admitted light samples, desired overrides, disposable Controller
samples, gameplay/unscaled clock values, package identities, and smoke logs.
Its schedules must be verified on the built player before claiming six-axis
certification.

See the [certification ledger](../../../docs/architecture/certifications/lighting-materials-certification.md)
for the current gate status.
