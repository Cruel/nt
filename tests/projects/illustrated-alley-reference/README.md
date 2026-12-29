# Illustrated Alley Reference

Permanent reference Project for illustrated scenes (parent #1021): a rainy alley and a small tea room with weather
presets and spatial audio, built from Compositions that a Project can copy. Nothing here is part of the engine's
built-in Materials.

Open the Project in the editor and press Play, or draw a Room:

```sh
build/cli/linux/noveltea --project tests/projects/illustrated-alley-reference render room alley --time-ms 1500 --output alley.png
```

## What to try

| Do this | It demonstrates | Where |
| --- | --- | --- |
| Watch the alley | Parallax layers under a drifting Camera, a passerby deformed by four weights, and all six Compositions with two lanterns | `compositions/environment`, `stages/alley` |
| Click the left lantern and choose a preset | Eased Scene cues on `Rain Intensity`, `Wind`, `Neon Flicker` and `Time of Night` | `scenes/weather-*` |
| Choose "Watch a storm pass" | A Scene that overrides the weather, waits for it, and gives it back with `resetAll` | `scenes/passing-storm` |
| Click the right lantern | A gust from Lua that takes over only the wind and the sign, waits, and lets go | `interactions/alley` |
| Click the shop door, or use the exit | Rain, puddle and neon go on behind the wall while the kettle fades in | `rooms/tea-room`, `scripts/weather.lua` |
| Click the tea room window | The same presets, seen and heard from inside | `interactions/alley` |
| Set the Property `storminess` to 0 or 1 | A Global Property as the starting weather | `variables/storminess` |

- **One set of inputs.** The Composition `environment` maps its four inputs onto everything inside it, so a preset
  names one mount.
- **Flicker amount.** A track has a fixed depth. `environment` gives a healthy sign more power than it can use, and
  the sign clamps it, so the dips show only as `Neon Flicker` lowers the power.
- **Sound.** `rain-sound`, `puddle-sound` and `neon-hum` sit at the place they come from, and the inputs drive their
  gain. The kettle belongs to the tea room Stage, so the dissolve fades it.
- **Doorway.** Both Rooms mount the continuous Stage `alley`, each with its own Camera. The weather and the loops
  therefore continue without a restart or a second copy. A `before-enter` hook sets a low-pass filter on the ambience
  bus: the rumble of the rain stays, the splashes nearly vanish, and the sign becomes faint. The kettle is a Sound
  Effect, so the filter leaves it alone.
- `composition-board` shows two mounts of each Composition, except rain, with different inputs. Draw it with
  `render room`.

## Artwork

[`artwork.json`](artwork.json) lists every painted layer with its size, transparency, mask and purpose.
`python3 generate-assets.py --list` prints it as a table. The pictures are placeholders at the final names
and sizes, made with the masks and Asset records by:

```sh
python3 tests/projects/illustrated-alley-reference/generate-assets.py          # add --check to compare only
```

To replace a placeholder with approved art:

1. Save it over `assets/images/<name>.png` with the listed size. An `alpha` layer needs an alpha channel
   and an `opaque` layer must not have one.
2. Add `source` and `license` to its entry in `artwork.json`. The generator then leaves that picture and its
   mask alone, and `--check` tests only the picture's size and transparency.
3. Redraw the mask named in the list if the shapes moved.

No record changes.

The four loops in `assets/audio` are generated placeholders too, under the license of this repository.

## Compositions

Numbers run from 0 to 1 unless noted. Positions are Canvas pixels.

| Composition | Origin | Inputs | What it shows |
| --- | --- | --- | --- |
| `rain` | Top left of a 1280×720 view | `intensity`, `wind` | Two emitters in a flattened group with a Visual Mask, so the space under the left awning stays dry. `intensity` drives both rates; close drops start late on a curve. `wind` leans the layers by different angles |
| `puddle` | Top left, 384×128 | `rain`, `glow`, `reflection` (image) | A shallow-water field bends a painted reflection. `rain` drives ripple size, water speed and opacity. `glow` brightens only the painted lights. Exports the surface `water`; the pointer disturbs it |
| `lantern` | Hook, at the top center | `glow`, `wind`, `tint`, `flicker-rate` (0 to 4) | `glow` drives the paper's emission, the flame and the halo. The flame flickers with an inline Ambient Motion Entry in the form that Animate > Flicker writes. The pointer pushes it on a spring, and a click sends the signal `touched` |
| `hanging-cloth` | Middle of the rod | `wind`, `wetness` | Grid sway of 2 to 14 pixels, held at the rod by a weight image. `wetness` darkens the cloth |
| `steam` | Middle of the vent | `amount`, `wind` | Puffs that start only between the vent's bars, through an emission mask |
| `neon-sign` | Top left, 256×128 | `power`, `accent-power`, `tint` | Two tube groups in one picture, lit through two channels of one mask. `power` also drives the light on the wall |

- Bloom needs an output with `colorPipeline: hdr`. On an SDR output the emission is left out.
- `wind` changes sway amplitude but never frequency, because a changed frequency would make the swing jump.
- `flicker-rate` is a playback rate, so no Motion Track may animate it.
- Rain uses two of the sixteen simulations in a frame. Puddle and steam use one each. The board uses six.

## Checks

```sh
python3 tests/native_cli/illustrated_alley_reference.py --cli build/cli/linux/noveltea --render
```

It checks the generated files, replaces the artwork in a copy, and draws the board to show that an input or
track of one mount never changes the other. It also runs the authored Test `playthrough`: the menu, both Rooms, the
muffled ambience, the Lua gust, Save, Load, Rollback and Skip. CTest runs it as `illustrated_alley_reference_native`.

```sh
xvfb-run -a python3 tests/native_cli/illustrated_alley_reference_player.py \
  --cli build/cli/linux/noveltea --player build/linux-debug/apps/player/noveltea-player
```

An authored Test cannot see Composition Inputs, and its easings end at once. This script therefore plays a Debug
player, saves, loads, rolls back and skips during weather changes, and reads the inputs from the save files. It also
checks that the alley keeps one occurrence through the doorway. CTest runs it as `illustrated_alley_reference_player`.
Rollback is refused while an awaited change runs, as everywhere in the engine.

```sh
python3 tests/native_cli/illustrated_alley_reference_wasm.py --cli build/cli/linux/noveltea \
  --preparation <noveltea-focused-preparation-certify> --web build/web-editor-preview/apps/editor_preview \
  --output <new-report-directory>
python3 tests/native_cli/illustrated_alley_reference_audio.py --cli build/cli/linux/noveltea \
  --player build/linux-debug/apps/player/noveltea-player --web build/web-debug/apps/player \
  --output <new-report-directory>
```

The first compares native and WebGL2 pictures within 3/255 for 99.5% of the pixels of each region. The rasterizers
cover the edges of thin rain streaks differently, so the storm is compared without rain, and the rain by the area
that it wets. Parity copies read the puddle with `nearest`, because devices round half floats differently. The script
also checks that the shelter and the shore stay dry, that deformed artwork outside its undeformed bounds is still
drawn, and that mounts stay independent.

The second goes from a clear night to a storm, into the tea room and back in both Debug players. It captures the real
output, through a silent ALSA device and through Web Audio, and measures the rain and the neon buzz.

Render `room composition-board` at 0 and 60 ms. The right sign is lit at 0 ms and dark at 60 ms, and the
left sign does not change.
