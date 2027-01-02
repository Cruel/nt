# CLI Rendering

`noveltea render` draws one saved record to a PNG without a window, a daemon or a player. It is a static
sample, not a gameplay screenshot and not a Project validation. The design decision is
[ADR 0006](../adr/0006-single-executable-cli-rendering.md).

The option list is in `noveltea render --help` (source: `tools/editor_tool/native_cli_help.txt`).

## Subjects

| Subject | What is drawn |
| --- | --- |
| `stage` | The authored camera outputs. `--camera` selects one unique camera node |
| `composition` | The Composition on a temporary Stage. `--space` is `canvas-2d` (default) or `world-3d`. `--inputs` names a JSON file with typed Contract inputs; omitted inputs keep their defaults |
| `room` | The declared starting state, with pure Conditions and Room compose hooks. No Room entry, lifecycle programs or gameplay HUD |
| `animation` | The authored canvas and default motion, or `--motion` |
| `layout` | A document or fragment at the reference resolution, with Contract defaults |
| `model`, `character` | See [Models](../rendering/MODELS.md) and [Character](../engine/CHARACTER.md). Standalone `model` previews (`render model`, `capture model`, and `review`) include a neutral default lighting rig (front-3/4 directional key light plus soft hemisphere fill) so lit materials such as MToon are readable without authoring a Stage; authored `stage` renders use only the Stage's own lights. `render character` defaults to full-body framing (`--framing full`) and supports `--framing head` on 3D Model Profiles to frame the humanoid `head` bone (with `gazeBinding.head`, head-joint, and bounds fallbacks for other rigs) |
| `text-style` | A sample of the style, or `--sample` text |
| `material` | Engine3D on a `cube` or `plane` (`--shape`), or a Simulation Material with `--prewarm <0..240>` |

Simulation captures use the native fixed-step renderer. Material swatches start from seed zero and
prewarm zero by default. Stage and Room captures initialize each authored Surface with its configured
seed and `prewarmSteps`. Static capture adds zero live simulation steps.

`--vrma` and `--gaze-target` work for `model`, `character` and `stage`. On a Stage, `--target-node` picks
the Model.

An input that names a resource uses the authored form:
`{"image":{"$ref":{"collection":"assets","id":"green"}}}`. Duplicate, unknown and wrongly typed inputs are
errors.

## Size, time and locale

- The default size is the Project reference resolution, or the authored canvas for an Animation.
- `--width` and `--height` are maximum bounds that keep the aspect ratio. They do not stretch or
  letterbox.
- The result may be at most 8192 pixels per side and 16,777,216 pixels in total. A Project with a larger
  reference resolution (up to 10,000 per side) needs an explicit smaller bound.
- `--time-ms` (0 to 86400000, default 0) sets every visual clock, including shaders and Layouts. Loading
  time never changes the picture.
- `--locale` selects localized Assets, Messages and fonts. The default is the Project locale.

## Continuous Capture

`noveltea capture model <asset-or-path> --output-dir <folder>` and
`noveltea capture stage <id> --output-dir <folder>` record numbered PNGs from one uninterrupted
`1/120 s` simulation, with a Capture Manifest (`capture.json`), optional VP9/Opus `capture.webm`,
automatic `speech.jsonl` when speech is active, and optional `poses.jsonl` on `capture model`.
Backends, exit codes and publishing follow `render`.

- **Time.** The worker prepares once and always simulates in ticks of 1/120 s. Loading, readback and disk
  speed never advance it, so a moment looks the same at every `--fps`. Frame *k* is at *k*/fps. Frames
  start at zero and stop before the duration.
- **Duration defaults.** When `--duration-ms` is omitted, the duration is the maximum of the active timed
  inputs with fixed tails: `--vrma` (`clipDurationMs + 1000 ms`), `--audio` / `--viseme-track`
  (`sourceDurationMs + 500 ms`), and `--motion-track` (`track.durationMs + 0 ms`). Without any timed
  input, `--duration-ms` is required.
- **Clip.** `--vrma` plays once and then holds its last pose. `--loop` repeats it without resetting
  springs. Without `--vrma`, `capture model` stays in its rest pose and embedded clips do not play.
- **Warmup.** `--warmup-ms` (default 1000) holds ambient `Motion Track`s, clips and speech/audio clocks
  at `t = 0` while 120 Hz springs and damping settle, so `frame-000000.png` lands at `0 ms` with settled
  hair/cloth and exact audio alignment. Material clocks run during warmup too. It is rounded up to a
  whole tick.
- **Stage capture (`capture stage`).** Evaluates live Stage lighting (strictly the Stage's own lights),
  mounted `Character`s (`Stage.cast`), ambient `Motion Track`s, Camera node animation, and 120 Hz spring
  bones. Reuses `render stage` selectors (`--camera`, `--target-node`, `--vrma`, `--gaze-target`,
  `--locale`). `Stage Controller`s stay disabled (`static_only = true`); Scene/Dialogue playback and
  `--dump-pose` are excluded. Default size follows the Project reference resolution (up to 1920×1920).
- **Springs.** `--springs live` (default) uses the game's solver. `neutral` leaves them out.
  On `capture model`, `--wind x,y,z` sets the world-space spring input and has no effect with neutral
  springs.
- **Camera (`capture model`).** `--framing full|head` (default `full`) selects full-body framing or
  head close-up framing using the same humanoid `head` bone / head-joint / bounds-fallback solver as
  `render character --framing head` (35° vertical FOV, tight near/far clips scaled to the head
  distance and full model radius). `--view front|back|left|right|three-quarter` frames the rest pose
  and stays fixed throughout the capture. The default is `front`. For a VRM facing +Z, left is +X and
  right is −X, from the avatar's point of view. Three-quarter is halfway between front and left.
  `--margin` increases the framing distance by a nonnegative fraction (default 0).
  For an exact camera, supply all three of `--camera-position x,y,z`, `--camera-target x,y,z`
  (world coordinates in metres), and `--camera-fov` (vertical degrees between 0 and 180).
  Combining any automatic framing option with an exact camera is a usage error.
- **Expressions and gaze.** On `capture model`, repeat `--expression name=weight` to set VRM expression
  weights from 0 to 1. The last value for a name wins. Unknown expression names are refused.
  `--gaze-target none|camera|world:x,y,z|node:path|anchor:id` uses the same target syntax as
  `render`.
- **Lip-sync & speech (`--audio`, `--viseme-track`).** Both `capture model` and `capture stage` drive
  the engine's ADR 0029 Speech Layer (4-tier rig projection with automatic RMS fallback, open-viseme
  normalization, `15/30 ms` `SmoothDamp`, `loudnessEmphasis`, post-smoothing `PP` forced closure,
  `35/150 ms` `speakingPresence`, `mouthPolicy`, and `mouth_mask`). Bare `Model` targets are wrapped
  through an ephemeral `Character` / `Stage.cast` (`autoMouthMask: true`, `mouthPolicy: override`).
  - `--audio <asset-id-or-path>` accepts a Project Audio Asset ID (using its current `speech/<id>.json`
    or prepared `speech.ntsp` Viseme Track when present, failing closed on malformed sidecars, and
    emitting a warning with in-memory `make_acoustic_viseme_generator()` fallback when absent or stale)
    or a local `.wav`/`.ogg`/`.mp3`/`.flac` file (supported zero-Project on `capture model`). Audio
    longer than 60 s is refused unless `--duration-ms` trims it to `<= 60000`.
  - `--viseme-track <file.json>` accepts either a full ADR 0029 Speech Sidecar object
    (`{ "visemeTrack": { "keyframes": [...] } }`) or a bare `{ "keyframes": [...] }` object in the
    canonical 15-viseme vocabulary, standalone or as an override for `--audio`.
  - Whenever `--audio` or `--viseme-track` is active, `capture.json` records the resolved projection
    tier (`explicit` / `auto-15-viseme` / `arkit-recipe` / `vrm5-fallback` / `rms`), bound/fallback
    targets, and `mouth_mask` status, and `speech.jsonl` is emitted automatically beside `capture.json`.
- **Motion Tracks (`--motion-track`).** `--motion-track <track-id-or-file.yaml>` injects a Project
  `motion-tracks` record ID or a local scratch `.yaml` file (standalone record envelope or bare track
  `data`) as a synthetic ambient entry without modifying Project files on disk. `self`-targeted tracks
  bind to `--target-node` (or the sole Model/Character on `capture stage`, or `object` on `capture model`);
  path-targeted tracks address public Stage nodes (or `[object]` and `[camera]` on `capture model`).
- **Size.** `--width` and `--height` are bounds, as in `render`. The default bounds are 1280×720 on
  `capture model`, and the Project reference resolution on `capture stage`.
- **Not run:** gameplay, Controllers and saves.

### Declarative model capture

Run `noveltea capture model --spec reel.yaml --output-dir out` to use a local avatar and several
VRM Animation clips from one file. Paths resolve relative to the spec file. The `avatar` and
`audio` fields can also name Project Assets. Optional settings include `visemeTrack`, `springs`,
`warmupMs`, `wind`, and `camera` with either `framing`, `view` and `margin`, or `position`, `target`,
and `verticalFov`. Output and timing flags such as `--dump-pose` and `--fps` remain available.

```yaml
avatar: avatar.vrm
clips:
  idle: idle.vrma
  wave: movement.vrma:Wave
springs: neutral
warmupMs: 0
camera: { view: three-quarter }
track:
  durationMs: 1800
  root:
    type: parallel
    durationMs: 1800
    children:
      - { type: modelClip, target: self, durationMs: 1000, clipAsset: idle, fadeOutMs: 200 }
      - type: sequence
        durationMs: 1800
        children:
          - { type: wait, durationMs: 800 }
          - { type: modelClip, target: self, durationMs: 1000, clipAsset: wave, fadeInMs: 200 }
```

Inside a capture spec, a plain `clipAsset` string names an alias in `clips`. It becomes a standard
Asset reference in the [Motion Track](../engine/MOTION_TRACK.md). A per-segment `clip` overrides the
alias's optional clip name. Local spec inputs are pinned and checked again before publication.

### Local files

`noveltea capture model ./avatar.vrm --vrma ./turn.vrma --output-dir out` works in any folder, without a
Project (including local `--audio`, `--viseme-track` and `--motion-track` files).

- An argument is a path if it contains a path separator (`/`, and also `\` on Windows) or ends in a
  supported local extension (`.vrm`, `.vrma`, `.wav`/`.ogg`/`.mp3`/`.flac`, `.json`, `.yaml`/`.yml`).
  Anything else is a Project record/Asset ID and needs a Project; without one the command exits with 3.
- Unsupported local extensions exit with 2. A missing, invalid or unsupported file exits with 4, and the
  message names it.
- Local and Project inputs can be mixed: a Project avatar or Stage can use local scratch `.vrma`, audio,
  viseme-track or motion-track files, and a local avatar can reference Project Assets or Motion Tracks.
- A local avatar never uses the settings of a Project around it. Its frame has the aspect ratio of a new
  Project. The files of such a Project are still protected from being replaced.
- All local files (avatar, movement, audio, viseme track and motion track) are copied and hashed once at
  the start and compared again before publishing. If any changed, the command exits with 5 and keeps the
  earlier capture. They are never written to.

A capture is limited to 60 s, 3,600 frames, 4 GiB of total output and 1920×1920. `--timeout-ms`
defaults to 600000 and may be at most 3600000. A single option outside its range exits with 2.
A combination that is too large exits with 4.

The size of the PNGs is checked before each frame is written. The manifest, optional pose data, automatic
speech log and optional video all count toward the total.
With software rendering, long captures at the largest size need a higher `--timeout-ms` than the default.

### Video

`--video` encodes a VP9 `capture.webm` and skips writing PNG frames by default (streaming raw RGBA8
pixels directly from the render worker into FFmpeg's stdin). Pass `--keep-frames` with `--video` to
emit both the numbered PNGs and `capture.webm`, matching `noveltea review`; `--keep-frames` without
`--video` is a usage error. When `--audio` is also set, the source audio is
muxed aligned to output frame 0 (`t = 0 ms`, post-warmup) using the bundled FFmpeg's built-in Opus
encoder (`-c:a opus -strict -2 -ar 48000 -ac 2`); audio longer than `durationMs` is trimmed to
`durationMs`, and a longer `durationMs` leaves trailing silence after audio EOF so final mouth release
and spring settle remain visible. The video includes every frame at the capture's resolution and fps.
Its playback duration is the frame count divided by fps, to WebM's time precision. A requested duration
that ends between frames still gives the last frame a full display interval. JSON output includes the
absolute path in `capture.video` and the boolean `capture.keepFrames`.

The bundled [FFmpeg](MEDIA_TOOLS.md#ffmpeg) encodes the video within the capture's timeout.
If encoding fails or the tool is missing, the command fails and keeps the previous output.

### Replacing an earlier capture

Running a capture again replaces the earlier result. The parent of the output folder must exist. The folder
itself must be one of these; anything else exits with 5:

- missing or empty
- an earlier capture: it holds a regular `capture.json` with the current manifest schema and version

A folder reached through a symbolic link, one that contains the Project or a source the capture uses, and
the usual authored folders and caches are always refused.

**Replacing deletes everything in the earlier folder**, including files someone else added. The new folder
is first completed and flushed beside the output as `.noveltea-render-*`, and the sources are checked again.
Then the two folders are exchanged and the earlier one is deleted. Until the exchange, any failure, timeout
or interruption keeps the earlier folder. If it cannot be deleted afterwards, the capture succeeds with a
`capture.leftover` warning that names it.

Linux and macOS exchange the folders in one step. A file system that cannot do this exits with 5; use a new
folder there. Windows moves the earlier folder aside first and puts it back if the second move fails.

A killed process (`SIGKILL`, power loss) can leave `.noveltea-render-*` folders beside the output. On
Windows, one of them may be the earlier capture.

### Capture Manifest

`capture.json` has `schema: "noveltea.capture-manifest"` and `version: 1`.

| Field | Content |
| --- | --- |
| `subject`, `stage` | On `capture stage`, `"subject": "stage"` and `stage` (`id`, `camera`, `locale`, `targetNode`, `clip`, `gazeTarget`) instead of `model`/`clip` |
| `model`, `clip` | On `capture model`: `assetId`, or `file` with the name of a local file, and the hash of its source. `clip` adds its name, own duration and `loop`, or is `null` |
| `camera` | On `capture model`: `mode` (`automatic` or `exact`), world `position` and `target` in metres, `rotationDeg` (XYZ components applied in Y-X-Z matrix order), `verticalFovDeg`, and `near` and `far` clip distances in metres. Automatic framing also records `view` and `margin` |
| `width`, `height`, `fps`, `durationMs` | What was recorded |
| `simulation` | `ticksPerSecond`, `warmupTicks`, `springs` and (on `capture model`) world-space `wind` |
| `expressions`, `gazeTarget` | On `capture model`: requested expression weights by name, and the gaze target string or `null` when omitted |
| `pose` | On `capture model`: `"poses.jsonl"` when `--dump-pose` was passed, otherwise `null` |
| `speech`, `speechLog` | Present when `--audio` or `--viseme-track` is active: resolved `projectionTier`, `playsVisemes`, bound `visemeTargets`, `fallbackTarget`, `mouthMask` status, `source`, and `"speech.jsonl"` |
| `motionTrack` | Present when `--motion-track` is active: `id` or local `file` + `sourceRevision`, `durationMs` and `loop` |
| `requestedBackend`, `renderer` | The option, and the actual backend and device |
| `sourceRevision`, `sources` | The prepared revision, and the hash of every Project file it used (empty if it used none) |
| `frameCount` | Total number of captured frames (present even when `--video` omits PNG files) |
| `video`, `keepFrames` | Present when `--video` is passed: `"capture.webm"` and whether numbered PNGs were kept (`--keep-frames`) |
| `frames` | `file`, `tick`, `timeMs` and `sha256` of each PNG (empty `[]` when `--video` is passed without `--keep-frames`). `tick` / `ticksPerSecond` is the exact time in seconds, counted from the end of warmup |

### Pose dump (`--dump-pose`)

With `--dump-pose`, `poses.jsonl` is written beside `capture.json`. It is JSON Lines with one record per
captured frame in order:

```json
{"schema":"noveltea.capture-pose","version":1,"frame":0,"tick":0,"timeMs":0,"units":"meters","axes":"gltf","nodes":[{"index":0,"name":"hips","parent":null,"local":{"matrix":[1,0,0,0,0,1,0,0,0,0,1,0,0,1,0,1],"position":[0,1,0],"rotation":[0,0,0,1],"scale":[1,1,1]},"model":{"matrix":[1,0,0,0,0,1,0,0,0,0,1,0,0,1,0,1],"position":[0,1,0],"rotation":[0,0,0,1],"scale":[1,1,1]}}]}
```

- **Units and axes:** metres, glTF right-handed Y-up (`+Y` up, `+Z` forward). Quaternions are `[x, y, z, w]`.
  `matrix` is a 16-element column-major 4×4 matrix.
- **Transforms:** each node carries its drawn pose (including gaze targets, springs, constraints and clip
  evaluation) in both `local` space (relative to its parent) and `model` space (relative to the Model root).
  `matrix` is always present and exact even when a nonuniformly scaled parent and rotated child introduce
  shear; `position`, `rotation` and `scale` are `null` when a transform cannot be decomposed to exact TRS.
- **Node identifiers:** every glTF node in the Model is exported (including nodes outside the selected scene).
  `index` is the glTF node index in the Model, stable for a given avatar file, ordered ascending. `name` is
  the node name and `parent` is its parent's `index` or `null` for a root.
- **Size limit:** `poses.jsonl` is capped at 256 MiB and counts toward the 4 GiB capture limit.

### Compare a capture in Blender

1. Capture the same avatar and clip you will open in Blender. Include `--dump-pose`, and use
   `capture.json` for the camera, actual image dimensions, frame rate and warmup. Keep the
   imported avatar at its original scale and origin. Use square pixels and the captured
   `width` and `height` at 100% resolution.
2. For a Blender scene using the usual glTF import orientation, convert NovelTea world
   positions and directions from `(x, y, z)` to `(x, -z, y)`. Set a perspective camera
   at the converted `position`. Aim its local −Z toward the converted `target` and keep
   local +Y as close as possible to Blender world +Z. For a directly vertical shot, align
   camera local +X with world +X. Use vertical sensor fit and set the focal length to
   sensor height divided by `2 × tan(verticalFovDeg / 2)`, with the angle converted to
   radians. Match `near` and `far` and leave camera shift at zero.
3. Set Blender's output rate to the manifest's `fps`. Align the first exported Blender
   frame with capture frame zero and the clip's start. Give the spring solver
   `warmupTicks / ticksPerSecond` seconds before that frame while holding the clip's first
   pose. Use preroll or substeps to match the duration when it falls between output
   frames. Match the spring mode and, if used, convert the wind direction and match the
   expression and gaze settings.
4. Read one line of `poses.jsonl` per captured frame. Match frames by `tick / ticksPerSecond`
   and map the glTF node `index` to the imported rig. Use `model` transforms for an
   avatar-wide comparison after converting axes, and `local` transforms for joint motion
   after accounting for Blender's imported bone axes. The dump uses metres and xyzw
   quaternions. Different solvers may move differently even with matching inputs.

## Avatar Review

`noveltea review <avatar.vrm|asset-id>... [--output-dir <folder>] [--motion <file.vrma>]... [--keep-frames]`
produces an offline Avatar Review using the built-in `humanoid-review` Review Preset.

- **Batch reviews.** Passing several avatars runs them one at a time with the same preset, `--motion`
  clips (pinned once at the start so every avatar gets identical bytes), and settings. Each avatar goes
  in its own subfolder named after the file or Asset ID. Matching folder names (Unicode case-folded) and
  the reserved comparison page name `index.html` are refused with exit 2 before any work starts. If one
  avatar fails (invalid file, missing Asset ID Project, or render/timeout failure), the remaining avatars
  still run, and the command exits with the first failure's exit code and names the failed avatar(s). A
  batch in which no new avatar succeeds leaves any previous comparison `index.html` intact. Interrupting
  a batch stops immediately, leaves no child processes behind, keeps earlier completed results, and exits
  with 130.
- **Comparison page.** A batch writes a top-level `index.html` using the same embedded offline template.
  It lets you pick any still, expression sheet, turntable or movement and compare every avatar side by
  side (with synchronized Play / Pause / Restart controls for video items), shows failed and interrupted
  avatars clearly, lists skipped items and warnings per avatar, and links to each subfolder's full
  `index.html`.
- **JSON output.** For a single avatar, `review` keeps the single-avatar fields (`output`, `avatarDir`,
  `manifest`, `page`, etc.). For a batch, `review` sets `mode: "batch"` with counts, `interrupted`,
  top-level `output` and `page`, and an `avatars` array listing each avatar's `id`, `folder`,
  `avatarDir`, `success`, `exitCode`, `status` (`ok`, `failed` or `interrupted`), `diagnostics`, and
  (when successful) its full output paths and counts.

- **Stills.** Five fixed views (`front`, `back`, `left`, `right`, `three-quarter`) with consistent
  lighting, rest-pose framing and resolution (`--width` and `--height`, default 1280×720, up to
  1920×1920).
- **Expression sheet.** `expressions.png` arranges the 14 standard VRM 1.0 preset expressions in four
  labelled rows: neutral (`neutral`), emotions (`happy`, `angry`, `sad`, `relaxed`, `surprised`), vowels
  (`aa`, `ih`, `ou`, `ee`, `oh`) and blinks (`blink`, `blinkLeft`, `blinkRight`). Missing expressions are
  drawn as skipped placeholders and listed in `skipped` with a reason; the review still succeeds.
- **Turntable.** `turntable.webm` is a 4 s, 30 fps silent VP9 WebM video with live springs. The camera
  orbits 360° around the rest-pose framing target in world Y; the avatar itself does not turn, so its
  springs keep the exact same pose as with a still camera.
- **Movements.** Five shipped VRMA clips (`head-turn-stop`, `body-turn-stop`, `idle`, `walk`, `sprint`)
  play from the `three-quarter` view with live springs (`30 fps`, `1000 ms` warmup) as VP9 WebM videos.
  The turn-and-stop clips play once plus a 1000 ms settle hold; the looping clips play with `--loop`
  semantics (`walk` and `sprint` run at least 2667 ms). Repeat `--motion <file.vrma>` to add custom
  VRMA clips beside the built-in ones (played once plus a 1000 ms hold). An invalid motion file exits
  with an error naming it.
- **Hips horizontal lock.** Review movements hold the hips' horizontal position fixed in model space so
  the avatar stays in frame (vertical motion and rotations are kept). The report states that drag from
  forward travel is not shown. `capture` plays clips unchanged.
- **Missing springs.** If an avatar defines no spring bones, the review still succeeds and lists the
  missing springs in `skipped` with a reason.
- **Videos and frames.** Videos are encoded by the bundled FFmpeg by default. PNG frames are dropped
  unless `--keep-frames` is given, in which case they are saved under `frames/<id>/frame-%06d.png`.
- **Timeout.** `--timeout-ms` (default 600000, maximum 3600000) applies per avatar.
- **Avatar summary, warnings and skipped items.** `review.json` carries `schema: "noveltea.avatar-review"`
  and `version: 1`, with avatar identity/hash, metadata, rest bounds, node/mesh/material/texture/skin,
  humanoid bone, expression, spring and constraint counts, stills, expression sheet status, turntable,
  movements, notes, warnings and skipped items.
- **Offline page.** `index.html` is inflated from the template compressed into the CLI at build time
  (`tools/editor_tool/native_cli_review_page.html`) and embeds the same data as `review.json`. It uses
  relative links, a small inline script, no framework and no network requests. Avatar names, metadata
  and motion filenames are always inserted as plain text. `index.html` carries no compatibility promise.
- **Output folder.** Results are written to a subfolder named after each avatar. When `--output-dir` is
  given, the parent must exist and the folder follows the same replacement rules as `capture`, recognizing
  NovelTea's own `review.json` (or an earlier batch folder containing NovelTea's top-level `index.html`
  and recognized avatar subfolders). When `--output-dir` is omitted, `review` creates a new, uniquely named
  folder in the system temporary directory, leaves the completed review there and reports its path in
  both text and JSON output. The system may delete temporary reviews automatically, and some sandboxed
  browsers cannot open files stored in the system temporary directory.
- **Local files.** A `.vrm` path runs from any directory without a Project, creates no Project files or
  saves, and re-checks the input and `--motion` digests before publishing. An invalid avatar, invalid
  motion file or failed render exits with an error.

## What may run

Only static initialization runs: Layout Lua, embedded RML scripts, load events, pure Conditions and Room
compose hooks. They share a budget of 1,000,000 Lua instructions
(`static_instruction_budget` in `engine/src/script/lua/script_runtime.cpp`). Gameplay commands, saves,
input and frame callbacks are not available.

A dependency that cannot be resolved completely is an error. Errors in unrelated records do not block a
render.

## Backends

`--backend` is `auto` (default), `hardware` or `software`. An explicit choice is never replaced, and an
unknown device never satisfies it. `noveltea render status` draws and reads back a test frame without a
Project.

| Platform | Backend | Software |
| --- | --- | --- |
| Linux | OpenGL through surfaceless EGL; no display or Xvfb | Supported. `auto` retries once in software if graphics initialization fails or the worker crashes before answering |
| Windows | OpenGL through a hidden window owned by bgfx, in a desktop session | Only with `NOVELTEA_RENDER_WINDOWS_SOFTWARE=1` and a trusted Mesa `opengl32.dll` and `libgallium_wgl.dll` beside the engine worker. Without the variable, those files make rendering fail |
| macOS arm64 | Metal without a window | None. A software request exits with 6 |

NovelTea does not ship Mesa. Windows services and Session 0 are not supported. A Metal device may be
paravirtual, so a hardware result does not prove a physical GPU.

Video-backed Animations need the pinned FFmpeg the first time. A verified cache entry does not.

## Output and exit codes

`--output` must be a `.png` path in an existing folder that is not a symbolic link, outside authored
sources and caches. A failed render leaves an existing file unchanged. Do not write to the sources or the
output folder at the same time: replacing a file is atomic, but it is not a conditional transaction.

`--timeout-ms` (1 to 600000, default 120000) covers preparation, drawing and publishing. An operating
system call that cannot be interrupted may last longer.

With `--json`, `render` appears only after the PNG was published, and `render status` returns
`renderStatus`. Both report the actual device; never infer it from the platform.

| Exit code | Meaning |
| --- | --- |
| 0 | Published PNG, or graphics available |
| 2 | Wrong usage |
| 3 | The Project could not be opened |
| 4 | Record, input, dependency, script or size rejected |
| 5 | Sources changed during the render, or the output could not be published |
| 6 | No usable graphics, worker or system Asset; preparation process failure; timeout |
| 70 | Invalid worker response or internal error |
| 130 | Interrupted |

## How it is built

1. `native_cli_render.cpp` checks the options and opens a private temporary folder.
2. It starts the same executable again as a preparation process. That process pins the sources, compiles
   only what the record needs, and prepares media and shaders.
3. `noveltea-engine-worker --render` (`engine_worker_render.cpp`) draws the frame through the
   [focused preview](../architecture/OVERVIEW.md) host and writes `frame.png` in the private folder.
4. The parent checks the sources again, checks the PNG and its digest, and publishes it.

`capture` uses the same steps with the worker operation `capture-frames`. After preparation,
`EngineTooling::begin_continuous_capture()` turns the static preview into a live one, and
`advance_continuous_capture()` moves its clock one tick at a time. Non-rendered `1/120 s` sub-ticks
advance springs, clips, damping and speech while deferring visual batch and world-geometry rebuilds
until the rendered tick; GPU readback and PNG encoding pipeline across frames via `RenderHost`'s
readback ring and `EngineTooling::pump_capture_readback()`. When `--video` runs without
`--keep-frames` (or `review` runs without `--keep-frames`), the worker streams raw RGBA8 frames
over `stdout` directly into the supervised FFmpeg encoder's `stdin`. Engine ticks only draw the current time.
Never advance once per output frame: springs discard time beyond 50 ms per advance. Limits and frame names
are in `native_cli_capture_contract.hpp`.

For local files, the parent copies them into a third private folder. The preparation process builds a
temporary Project there: a new default one for a local avatar, or copies of the pinned Project sources for a
Project avatar. It adds each file as a Model Asset and then runs the shared preparation on that Project. The
recheck compares the original files and the sources of the real Project, not the temporary one.

`native_cli_render_protocol.hpp` holds the worker messages and the retry. `native_cli_render_transport.hpp`
and `native_cli_render_transport_windows.hpp` hold processes and publishing. All are in
`tools/editor_tool/`.

Keep these rules when changing it:

- The worker and the preparation process never learn the final path. Only the parent publishes the result.
- Preparation, worker and media processes stay inside one process group on POSIX, or one Job Object that
  is closed with the parent on Windows, so a timeout or interruption ends them all.
  The capture encoder goes through the render supervisor directly. Video Asset preparation uses
  `tooling_alpha_encoder.cpp`, which creates its own group everywhere except inside a render.
  On Linux the parent also collects processes that a killed child leaves behind.
- The recheck always compares the pinned sources byte for byte. It may skip a second full preparation only
  when every directory listing and every other file in the Project is proven unchanged. Anything else,
  and every Windows render, uses the full recheck.
- The reused preparation in `.noveltea/cache/focused-render/` follows the same proof. A mismatch prepares
  again; it is never an error.
- Rendering never writes authored sources, localization tracking or saves.
- Extend the shared focused preparation for new record kinds. Do not add a second compiler path.

## Testing

`ctest --test-dir build/linux-debug -R '^native_cli_(render|focused)' --output-on-failure` runs the main cases.
`native_cli_render_model_capture` (`tests/native_cli/model_capture.py`) covers `capture model`, and
`native_cli_render_stage_capture` (`tests/native_cli/stage_capture.py`) covers `capture stage`,
`--audio`, `--viseme-track`, and `--motion-track`.
`native_cli_render_transport` (`tests/tooling/native_cli_render_transport_tests.cpp`) covers publishing, and
starting, cancelling and cleaning up processes.
The installed gates without a display or GPU are in [the native CLI test guide](../../tests/native_cli/README.md).

<!-- not-in-repo: build/linux-debug -->
