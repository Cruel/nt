# Video authoring audit

Audited 2026-12-19 at `25781d38a`. These are observations and proposed changes. The current
contracts are in [Animation](../../engine/ANIMATION.md), [media tools](../../editor/MEDIA_TOOLS.md)
and [native video](../../assets/NATIVE_VIDEO.md).

**Make an imported clip immediately placeable and visible.** Keep the reusable Animation and
its timing semantics under the hood. An author should be able to compose a scene without
knowing how the player stores video or waiting for a complete runtime encode.

## Where the time goes

1. [Asset import](../../../editor/src/main/services/media-import-validation-service.ts)
   asks FFmpeg to decode one frame. The [Animation editor](../../../editor/src/renderer/editors/animations/AnimationEditor.tsx)
   seeks a muted HTML video using the original source. Changing Target FPS can separately
   request a full timing scan. None of these operations needs to encode VP9.
2. [Focused preparation](../../../tools/project_authoring/native_focused_preview_preparation.cpp)
   resolves a dependency subset and stages prepared video before handing the document to the
   presenter. [Physical runtime preparation](../../../tools/project_authoring/native_runtime_physical.cpp)
   uses the same [native media implementation](../../../tools/project_authoring/native_runtime_media.cpp)
   for Play and export. Either path can explain the observed FFmpeg arguments. There was no
   trace of the original editor session to identify the initiating request.
3. On a miss, the native path verifies and snapshots the source, decodes it for timestamps,
   scales and pads to the Animation canvas, encodes VP9, decodes the result for verification,
   then decodes the source again for alpha detection. For the opaque 1080p MP4 these four
   FFmpeg passes took 1.5, 125.0, 1.8 and 1.7 seconds respectively. The two source probes
   used identical arguments. WebM can require a different decoder for alpha. Transparent
   sources can additionally produce a lossless animated WebP mask.

### Measurements

Linux x86-64, Ryzen 7 5700G, existing staged CLI and pinned FFmpeg 9.0.1 (r3).
Each test used a 20-second 30 fps H.264 `testsrc2` clip at its own canvas size.
The first two rows time the encoder process within a cold runtime package export.
The last two replay the captured 1080p encoding command with changed options.

| Canvas and VP9 settings | Encode | WebM | Decoded frames |
| --- | ---: | ---: | --- |
| 720p current | 62.8 s | 38.8 MiB | 600 |
| 1080p current | 125.0 s | 76.5 MiB | 600 |
| 1080p lossless, CPU-used 4, four threads, row multithreading | 34.5 s | 79.5 MiB | Identical to current 1080p |
| Same speed settings, lossless off, CRF 28, bitrate 0 | 18.7 s | 20.2 MiB | Different pixels |

All three 1080p streams had 600 packets, identical packet timestamps and durations, and
20 s duration. Decoding both lossless streams yielded identical raw frame SHA-256 hashes.
Lossless here applies after conversion to 8-bit YUV 4:2:0. The source was 12.8 MiB. Complete
1080p Feature Lab export took 144.3 s, including unrelated project work.

These are single runs under variable host load with some concurrent checks. The faster
settings are candidates. Check repeatable output bytes, decoder compatibility, seek and loop
behavior, transparency, quality and size on real footage before choosing a shipping profile.
Even the fastest run is too slow to block placement.

### Pixel art follow-up, 2026-12-20

The pinned FFmpeg encoded 600 synthetic RGB frames at 320 × 180 and 30 fps with the current
VP9 preparation settings, including a maximum keyframe interval of 30 frames. The input was a
ten-color tiled background and a striped 16 × 16 square. These figures describe opaque color
only and exclude any separate alpha mask.

| Input | WebM bytes | Median inter-frame packet |
| --- | ---: | ---: |
| Repeated first frame | 643,253 | 18 bytes |
| Square moving horizontally one pixel per frame | 889,558 | 412 bytes |
| Random changes in the top eight rows of the background | 2,709,524 | 3,498 bytes |

For the moving square, 20 keyframes accounted for 627,848 bytes. Changing only the maximum
interval to 120 frames reduced the file to 417,098 bytes with five keyframes. Longer intervals
can increase decoding work for seeks. Scrub and loop latency were not measured.

The decoded 4:2:0 samples matched the converted encoder input across all 600 frames. After a
BT.709 round trip back to RGB, 5,695 of 57,600 first-frame pixels differed from the source by
more than 10 levels in at least one 8-bit channel. This measures the FFmpeg conversion path,
not rendered player output. Exact palette preservation needs a separate acceptance check.

## Recommended work in priority order

### 1. Fix placement and first paint together

- [Scene Tree drops and the Video picker](../../../editor/src/renderer/editors/stages/stage-node-presets.ts)
  reject a raw video and list only Animations containing video motions, respectively.
  The [Inspector](../../../editor/src/renderer/editors/stages/inspector/StageVisualInspector.tsx)
  disables Video when none exist. New Animation starts with an empty sprite sequence.
  [Import Animation](../../../editor/src/main/services/asset-import-service.ts) accepts raster images.
- Let drag/drop, Add Video and the Inspector accept a Video Asset or an existing motion.
  Create a full-length motion with source aspect and timing on first use, or reuse an
  unambiguous equivalent. Never silently change an existing trim. Make creation and placement
  one undoable command. Surface silent playback, source dimensions, duration, trim, loop
  and sampling. Treat synchronized movie audio as a separate product decision.
- Show a poster from a bounded decode immediately in the existing viewport, keeping selection
  and transforms live. Request a time sample or a fast proxy only when needed for scrubbing
  or playback. Clearly label approximations. Reserve final media for explicit runtime
  fidelity, Play, Test or export. Keep proxy and final identities separate.
- Acceptance should include a project with zero Animations, Undo/Redo, save/reopen and
  a cold 1080p drop. Assert zero full encodes for placement, moving and resizing. Measure
  time to first visible frame independently of total preparation.

### 2. Close a package correctness gap before optimizing delivery

A French variant rendered blue with `render animation --locale fr`. With French as the
export default, the compiled asset mapped French and French Canadian to the blue variant.
The archive contained both source MP4s and only one prepared WebM. Its first frame was red,
matching the base source. This was verified by decoding the archive entry. Full player
playback was not exercised.

Focused preparation substitutes the selected physical source. Export prepares from the base
motion reference. [Presentation](../../../engine/src/world_presentation.cpp) and
[duration lookup](../../../engine/src/runtime/running_game.cpp) index by Animation and motion.
Prepare each distinct included realization and resolve the same variant for rendering,
prefetch, duration and completion. Until supported, diagnose mismatches before shipping.
Test direct and inherited locale mappings, source fallback, locale changes and differing
durations across focused preview, Play and packaged native/Web playback.

### 3. Eliminate repeated work and make long jobs controllable

- Rendering only `colors` from a two-motion Animation produced two encodes. Repeating the
  focused render produced zero new encodes. Export then encoded both again. Editing only the
  Animation label and exporting repeated both encodes. A separate unchanged repeat export
  hit the whole-artifact cache. Preserve that hit while fixing misses underneath it.
- The cache key includes Animation and motion IDs. The saved export path skips the early
  verified media lookup when no working cache root is supplied. Two records with identical
  inputs, one unplaced, produced two byte-identical WebMs at different paths even with
  unused Asset exclusion enabled. The archive also included the original MP4 with its
  original tracks. Shipping silent prepared media can still distribute embedded audio.
- Cache probes by verified source revision. Share physical bytes by source, range, sampling,
  canvas, conversion, codec settings and tool identity across consumers. Keep per-motion
  references separate and coalesce simultaneous requests. Preserve revision checks and leases.
  Limit focused work to demanded motions. Account for dynamic selections before pruning
  exports. [Package validation](../../../engine/src/core/compiled_package.cpp) currently
  requires prepared media for every retained video motion. Update inventory and validation
  together if omitting source payloads used solely for preparation.
- Expose the requesting operation, clip, phase, progress, cancel and retry. The editor
  [focused host call](../../../editor/src/main/services/native-focused-preview-preparation.ts)
  checks freshness around the invocation. Pass cancellation through to FFmpeg when the last
  consumer leaves. Distinguish cancellation, the three-minute per-process limit, diagnostic
  overflow and oversized output. Keep the last valid preview on failure.

### 4. Make inspection responsive and failures predictable

The [Target FPS probe](../../../editor/src/main/services/video-source-timing-service.ts)
uses synchronous FFmpeg in Electron main. Move it off the event loop, bound and cancel it,
and reuse the source timeline. [Original media delivery](../../../editor/src/main/services/project-original-asset-service.ts)
hashes the full file on URL resolution and again on fetch, serves whole responses without
byte ranges, and caps input at 128 MiB. Native preparation reads up to 512 MiB and checks the
128 MiB encoded limit after encoding. Authoring and preparation allow a 10,000-pixel side
while the [native decoder](../../../engine/src/media/native_video_decoder.cpp) caps it at 8,192.
Report target constraints early, stop oversized encodes promptly, and offer a smaller canvas.
Provide a fallback when FFmpeg accepts a source the browser cannot decode.

## Reproduction and verification gaps

Use disposable Feature Lab copies. Replace `opaque-colors` via the
[fixture helper](../../../scripts/video-package-certification-fixture.mjs) function
`changeVideoSource`, remove the range on `opaque-color-loop` and match the canvas to the
source. Generate the 1080p input with the following command.

```sh
ffmpeg -f lavfi -i testsrc2=s=1920x1080:r=30:d=20 -c:v libx264 -preset veryfast -threads 4 hd.mp4
```

Time `noveltea --no-daemon --json --project "$project" package export --output "$archive" --allow-localization-warnings`.
Use a timing wrapper around the staged FFmpeg via `NOVELTEA_FFMPEG` to count distinct
invocations. For the cache check duplicate the original short motion under a new ID and
run `render animation opaque-color-loop --motion colors --backend software --output "$png"` twice.
For the locale check map `opaque-colors` to a solid blue three-second video in
`i18n/assets/fr.yaml` and compare the first focused and packaged frames.

Both `scripts/certify-video-package-scenarios.mjs` and
`scripts/certify-transparent-video-package-scenarios.mjs` previously failed before media
processing because their shared fixture wrote the retired `room.data.presentationSpace.defaultView`.
`scripts/video-package-certification-fixture.mjs` now updates the active inline Stage `camera`
node under `data.stages` to a neutral `canvas-2d` view on the disposable copy (leaving
`tests/projects/feature-lab/` intact) and surfaces failures with explicit phases
(`CERTIFICATION_FAILURE phase=setup|encoder|package|player`).

Working reproduction (after building `build/cli/linux/noveltea`, `build/linux-debug/apps/player/noveltea-player`,
and—for `--web`—`build/web-release`, and populating Feature Lab's gitignored test models in fresh
checkouts/worktrees):

```sh
python3 scripts/fetch-test-models.py --offline --feature-lab
node scripts/certify-video-package-scenarios.mjs --scenario source --native
node scripts/certify-transparent-video-package-scenarios.mjs --native
```

Omit `--scenario` for the full opaque matrix (or add `--web` for browser raster/alpha smoke);
`NOVELTEA_CLI`, `NOVELTEA_FFMPEG`, `NOVELTEA_PLAYER`, and `NOVELTEA_WEB_BUILD_DIR` may override
default build paths. The localized color check and encode-count regression remain follow-up work.
Existing Feature Lab coverage demonstrates playback of a small clip. It cannot establish editor
latency or packaging parity.
