# Illustrated Alley Reference

Permanent reference Project for illustrated scenes (#1034, parent #1021). It holds reusable rain, puddle,
lantern, hanging cloth, steam and neon sign Compositions that a Project can copy. `composition-board`
shows two mounts of each, except rain, with different inputs. Nothing here is part of the engine's built-in Materials.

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
track of one mount never changes the other. CTest runs it as `illustrated_alley_reference_native`.

Render `room composition-board` at 0 and 60 ms. The right sign is lit at 0 ms and dark at 60 ms, and the
left sign does not change.
