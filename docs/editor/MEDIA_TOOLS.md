# Video preparation and FFmpeg

How a source Video Asset becomes the prepared video that players use, where the results are cached, and how
NovelTea ships FFmpeg. Playback is in [Prepared video playback](../assets/NATIVE_VIDEO.md), and authored
Animations are in [Animation](../engine/ANIMATION.md).

FFmpeg is an authoring tool that runs as a separate process. Players never contain or need it.

## Where the code is

| Work | Code |
| --- | --- |
| Preparing color and alpha | `tools/project_authoring/native_runtime_media.cpp` |
| Alpha encoding and checks | `tools/editor_tool/tooling_alpha_encoder.cpp` |
| Cache, leases and eviction | `tools/project_authoring/native_runtime_media_cache.cpp` |
| Preparing after import, priorities, cancelling | `editor/src/main/services/video-import-queue.ts` |
| Reading source sample times for the editor | `editor/src/main/services/project-video-preparation-service.ts`, `video-source-timing-service.ts` |
| Finding and checking FFmpeg | `editor/src/main/services/media-preparation-service.ts`, `tools/editor_tool/native_cli_media.cpp` |
| Pinned FFmpeg release and staging | `editor/src/shared/media-tool-pin.json`, `editor/scripts/private-media-tools.mjs` |
| Quality and resolution settings | `editor/src/shared/project-schema/authoring-video.ts` |

All preparation is native, for the editor and the CLI. The TypeScript encoders in
`editor/src/test-support/media-qualification/` are test helpers and must not reach production code.

## Working and delivery video

There are two recipes. They share one cache but have different keys.

- **Working** video is for import, focused preview and Play. It is small, fast and lossy, even when delivery
  is lossless. It respects the Asset's maximum resolution and the local **Working video height** setting.
- **Delivery** video is for export. Quality and maximum resolution come from the export profile, then the
  Asset, then the Project, then the built-in default. Play can also use it, as **Export quality**.

`vp9_profile_for_recipe()` in `native_runtime_media.cpp` lists the encoder settings for each quality.

- The whole source timeline is encoded once per recipe. Range, frame sampling and placement size are applied
  at runtime, so changing them does not encode again. Neither does changing the draw filter.
- Video is only ever scaled down, and keeps its shape.
- "Lossless" applies after scaling and conversion to 8-bit 4:2:0 color.
- A WebM that already fits the working recipe is used as it is, after its color, timing, keyframes and packets
  are checked. Delivery video is always encoded.
- HDR sources (BT.2020 PQ or HLG) are tone-mapped. Unknown HDR color data is refused, never relabelled.
- Only the first video stream is used. Sound is extracted only for
  [cinematic playback](../runtime/CINEMATIC_PLAYBACK.md).
- Export uses VP9 because no player has an AV1 decoder.
- Authored data never names a prepared file or a codec.

## In the editor

Import decodes one frame for the size, a duration hint and a thumbnail. After the Asset is published, the main
process queues its working video, even if nothing uses it yet. Opening a Project does not rebuild everything.
Opening a video, pointing at its row or editing its Animation moves it forward in the queue.

- The renderer asks for status by session and Asset. It must never supply an FFmpeg argument or a cache path.
- A failed preparation keeps the source and its record. The real sample times replace the duration hint when
  preparation succeeds.
- `preferences.backgroundProcessing` sets how many jobs run, their priority and thread count, and pausing. The
  limits are in `editor/src/shared/background-processing.ts`.
- A clip the user cancelled stays cancelled after reopening, until **Resume**. Work interrupted by closing the
  editor is queued again. The state is in `.noveltea/editor/video-preparation-state.json`.
- Quick settings changes are combined. The last good picture stays visible, marked as out of date, and late
  results are discarded. Settings that only affect export leave the working video alone.
- **Prepare for Export** in the Asset Inspector encodes one delivery video early. Estimated sizes are always
  shown apart from real ones.

Test playback and the native Test runners use the same prepared video list as an exported package. Do not
treat a Project with videos as runnable without it.

## The cache

Results are in `.noveltea/build/prepared-media/<contentHash>/`. The key covers the source bytes, the tool
release, the representation version and the picture recipe. It leaves out Animation IDs, ranges, sampling and
placement.

- Identical requests share one job. Cancelling one consumer does not stop work another still needs.
- Results are written to a temporary folder and published in one step, under a lock that works across
  processes.
- The size limit is 2 GiB by default. Change it in **Settings → Workspace → Video preparation cache**, or
  with `NOVELTEA_PREPARED_MEDIA_CACHE_MAX_BYTES`.
- Eviction removes leftovers and outdated entries first, then unused ones, oldest first.
- Entries in use are never deleted, even by **Clear Video Cache**. The cache reports being over its limit
  instead, and removes them later.
- Clearing the cache never touches sources, records or exported packages.

## FFmpeg

The pin file names the release, version and archive hash. Staging checks the hash before unpacking, then the
provenance, licenses and build configuration. Only the executable, licenses, provenance and a source notice
are shipped, in one of these places:

- CLI: `<cli-directory>/tools/ffmpeg/bin/ffmpeg[.exe]`
- Editor: `<resources>/tools/ffmpeg/bin/ffmpeg[.exe]`, beside `<resources>/bin/`

FFmpeg is found from the real location of the CLI. It is never put on `PATH`, looked up there, or added to
game packages and player templates.

- `noveltea --json media-tool check` reports the tool in use. A missing or unsuitable tool gives exit code 6
  and a `media.tool` diagnostic. It changes nothing.
- `NOVELTEA_FFMPEG` selects another build by absolute path. The check accepts any FFmpeg with the needed
  encoders, but preparing video requires version 9.0.1. Release checks clear this variable.
- [Continuous Capture](CLI_RENDERING.md#video) uses the bundled tool or absolute override to encode VP9
  in WebM. It requires the `libvpx-vp9` encoder and PNG sequence input. Encoding shares the capture
  deadline and runs before the result is published.
- `NOVELTEA_FFMPEG_ARCHIVE` gives a downloaded archive for offline builds. It must match the pinned hash.

To move to a new FFmpeg release, change the pin file, `kCurrentPreparedMediaToolRelease` in
`native_runtime_media_cache.hpp` and the version check in `native_runtime_media.cpp`. The release is part of
the cache key, so old results are prepared again.

## Checking a change

- `noveltea-focused-preparation-certify` (`tests/tooling/focused_preview_preparation_tests.cpp`): recipes,
  cache reuse, leases, eviction
- `editor/src/renderer/test/video-import-queue.test.ts`: priorities, cancelling, reopening
- `editor/src/renderer/test/private-media-tools-distribution.test.ts`: staging and layout
- `editor/scripts/certify-video-authoring-editor.mjs`: a cold import in the real editor, edits during
  preparation, reopening, cancelling, and the number of encodes each step costs
- `scripts/certify-video-package-scenarios.mjs`: real encodes in real packages. See
  [Prepared video playback](../assets/NATIVE_VIDEO.md#checking-a-change).
- Feature Lab's World Composition has an `opaque-video-animation` check. Its source has sound on purpose, to
  test the warning.
