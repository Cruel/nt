# Private media-preparation tooling

FFmpeg is a separate-process authoring tool, never a player dependency. The shared service owns
canonical opaque-video Animation preparation: source Video Assets become private VP9/WebM runtime
media with authoritative sample timing. Authored Animation data never names the generated representation.
The private target codec selection remains an implementation detail, not a stable authoring contract.

## Ownership and installation

`editor/src/shared/media-tool-pin.json` is the authoritative release/version/archive-hash pin for
[the nt-tools release](https://github.com/Cruel/nt-tools/releases/tag/ffmpeg-r3).
`editor/scripts/private-media-tools.mjs` downloads the host archive, verifies its pinned SHA-256 before
extraction, and validates the complete upstream provenance, checksums, corresponding sources, build
recipe, configuration (including libwebp animated-alpha encoding), and licenses. NovelTea then stages only the installed runtime subset: the
FFmpeg executable, license texts, provenance, and a notice pointing back to the pinned `nt-tools`
release for exact corresponding sources and build records. Build/source payloads and the upstream
internal `SHA256SUMS` are intentionally not copied into NovelTea distributions.

The existing release host CLI builds run this staging on Linux x64, Windows x64, and macOS arm64.
Each build executes the CLI's media-tool check from a relocated installation with spaces in its path.
Editor staging copies that verified tool bundle (or downloads the same pin when an explicitly supplied
CLI has no sibling bundle), then existing stage/package verification and relocation checks validate it.
The electron-builder resource declaration includes private tools separately from public CLI binaries.

Layouts:

- Standalone CLI: `<cli-directory>/tools/ffmpeg/bin/ffmpeg[.exe]`.
- Editor: `<resources>/tools/ffmpeg/bin/ffmpeg[.exe]`, beside—not inside—`<resources>/bin/`.

Only the existing public CLI directory participates in installer PATH integration. FFmpeg is not
added to PATH, game packages, or player templates. Resolution follows the real CLI executable,
including when the public CLI is a symlink, rather than the working directory or ambient PATH.
The standalone native C++ CLI invokes the pinned FFmpeg through its native host-process
boundary during physical runtime-artifact preparation. The Electron main-process tooling
resolves the same pin from the installed NovelTea CLI location. An explicit
`NOVELTEA_FFMPEG` override bypasses executable resolution entirely.

## Shared service and diagnostics

`editor/src/main/services/media-preparation-service.ts` is the editor-side resolver,
identity/capability check, and argv-based FFmpeg invocation adapter. The headless
native CLI has its own physical-preparation owner in
`tools/project_authoring/native_runtime_media.cpp`; it does not load a ScriptC
or Node authoring host. Both paths resolve the verified private tool rather than
relying on an ambient PATH executable. Do not expose raw arguments from authored
data or IPC.

After a successful Asset publication, Electron queues the admitted source path and revision
for the native `prepare-import-video` operation. The renderer requests status by session and
Asset ID. It never supplies an encoder command or cache path. See the
[working picture policy](../engine/ANIMATION.md#editor-video-preparation) for scheduling and limits.
Import, focused preview and Play use the same working recipe. The local
`preferences.videoCache.workingHeight` selects 480, 720, 1080, 1440 or 2160 pixels, while
`preferences.backgroundProcessing` (`resourcePreset`: `low` / `balanced` / `maximum`, `paused`:
boolean) controls background concurrency, OS priority, FFmpeg thread caps (`1` / `2` / `4`), and
global pause. `balanced` defaults to one background encode at a time (plus one interactive demand
slot). Deliberate per-clip cancellations are persisted in `.noveltea/editor/video-preparation-state.json`
as `Preparation Cancelled` with explicit **Resume** across Stage and Project reopen (and optional
restart prompts on Play and Export), whereas jobs interrupted by editor shutdown have their FFmpeg
process groups terminated cleanly and are automatically requeued on reopen. Native media preparation
reports `cancelled`, `timeout`, `diagnostic-overflow`, `output-size-limit`, `invalid-content`,
`source-drift`, and `infrastructure` as distinct `MediaFailureKind` outcomes.
The native host includes the working height ceiling and the VP9 compression and color settings in the working
cache key. Package export retains its separate full-resolution delivery recipe.

 Authoring-time sample timing inspection remains in
`video-source-timing-service.ts`; `project-video-preparation-service.ts` authorizes
the active Video Asset identity, rejects a mismatched renderer path, and reads a
bounded, contained, hash-verified regular-file snapshot through existing Asset
authority. The probe resolves FFmpeg from the installed NovelTea CLI location,
not the Electron executable location. It returns sample timestamps and endpoint,
not prepared runtime media. Independent media encoding/decoder qualification
helpers are test-only (`editor/src/test-support/media-qualification/`) and
production closure forbids them.
The native compiler hashes the verified source bytes plus the effective picture-preparation recipe
(`representationVersion` 7, pinned tool release `ffmpeg-r3`, `mode` [`working` or `distribution`],
`encoder` [`libvpx-vp9`], `colorConversion` [`bt709-yuv420p-8bit-tv`], `profile`, `gop`,
`maxWidth`, and `maxHeight` — excluding Animation IDs, motion IDs, `sourceRange`, `frameSampling`,
and logical canvas dimensions), selects only the first video stream, disables audio/subtitle/data
output, and emits a deterministic full-timeline source-timed VP9 WebM fitted aspect-preserving
without stretching or upscaling (plus an optional decoupled lossless animated WebP alpha sidecar
stored under its own `alphaContentHash`) beneath `.noveltea/build/prepared-media/<contentHash>/`.
The `focused-cache.json` metadata records the canonical `recipe` object alongside the verified
hashes and sample durations.

### Effective picture recipe and calibrated VP9 profiles

Distribution defaults live under Project `settings.video` (`quality` defaults to `high`;
`maxResolution` defaults to `{ kind: "project" }`, matching `settings.display.referenceResolution`),
may be overridden per Video Asset under `asset.data.videoEncoding`, and may be further overridden
per platform export profile under `export.profiles[].video` (precedence: Platform → Asset → Project
→ Built-in default). Resolution presets offer
`project`, `source`, `2160p` (3840 × 2160), `1440p` (2560 × 1440), `1080p` (1920 × 1080),
`720p` (1280 × 720), `480p` (854 × 480), and `custom` bounds (`1..8192`). Working previews apply
the stricter of the effective Asset bound and the local editor `workingHeight` 16:9 box, and
always use fast lossy compression even when distribution quality is `lossless`.

The Video Asset Inspector displays effective values and their origin (`Default`, `Project`,
`Asset`, `Platform`) for the selected export target, keeps rough pre-encode VBR VP9 heuristic size
ranges clearly separate from verified actual cached byte sizes (inspected via
`inspect-export-video-cache` without invoking FFmpeg), and provides **Prepare for Export**
(`prepare-export-video`) to build and preview a single distribution-quality clip directly from
source into the shared content-addressed cache without running a full export. Play defaults to
editor quality and also offers explicit **Export quality** playback alongside it. Identical
effective recipes across platforms, sessions, Play, and repeated exports reuse the exact same
cached output, while changing a single platform override regenerates only that affected output.

| Mode / Quality | Profile ID | Lossless | CRF (`-b:v 0`) | Deadline | `-cpu-used` | Max GOP (`-g`) |
| --- | --- | --- | --- | --- | --- | --- |
| Working preview | `working-crf32-realtime5` | Off (`0`) | 32 | `realtime` | 5 | 30 |
| Distribution — Low | `low-crf38-good4` | Off (`0`) | 38 | `good` | 4 | 120 |
| Distribution — Medium | `medium-crf31-good3` | Off (`0`) | 31 | `good` | 3 | 120 |
| Distribution — High *(default)* | `high-crf24-good2` | Off (`0`) | 24 | `good` | 2 | 120 |
| Distribution — Very High | `very-high-crf16-good1` | Off (`0`) | 16 | `good` | 1 | 120 |
| Distribution — Lossless | `lossless-good2` | On (`1`) | — | `good` | 2 | 120 |

`Lossless` is lossless relative to the encoder input **after** aspect-preserving scaling and
`8-bit YUV 4:2:0` (`bt709`, TV range) color conversion. Rapid settings edits in the editor
coalesce behind a `350 ms` debounce window (`VIDEO_SETTINGS_DEBOUNCE_MS`), retain the last valid
working picture visibly marked as pending replacement, discard stale completions via generation
fencing, and leave working media untouched on export-only changes (such as quality edits or
resolution bounds above the local working ceiling).

Motion trims,
`frameSampling` (`source`, rational `target-fps`, or `retain-percent`), and aspect-preserving
logical canvas fitting are applied at runtime against the shared `samples[]` timeline without
re-encoding.
Focused preview, editor Play, and saved CLI export consult and populate this verified cache with
in-process request joining (where cancelling one consumer does not terminate work still needed by
another), per-key cross-process locking, and atomic staging publication, while isolated working
callers reuse verified entries read-only without publishing into saved outputs.
Local cache storage is bounded by a configurable disk budget (default `2048 MiB` / `2 GiB`,
configurable from `64 MiB` to `65536 MiB` in **Settings → Workspace → Video preparation cache** via
`preferences.videoCache.maxBytes` in `~/.noveltea/config.json`, or overridden with
`NOVELTEA_PREPARED_MEDIA_CACHE_MAX_BYTES`), keeping generated cache data and preferences separate
from authored Project sources. When total cache bytes exceed the budget, eviction removes orphaned
non-active temporary directories, corrupt entries, and obsolete representation/tool entries first,
then unreferenced verified entries least-recently-used first, and finally remaining unleased
verified entries least-recently-used first. Active consumer leases (cross-process `.leases/` locks
and active editor preview/Play generations) and in-flight writes (`.locks/` and active staging
directories) are never deleted during budget eviction or manual **Clear Video Cache**; if protected
entries alone exceed the budget, the cache reports explicit overshoot (`overshoot` / `overshootBytes`),
and entries protected during a manual clear are marked in `.reclaim/` for safe deferred deletion
once active work ends. Clearing or evicting the cache never alters source videos, project records,
or exported packages; missing entries regenerate on demand while surviving verified entries are
reused after restart.
Runtime-package assembly deduplicates identical outputs into
`assets/.prepared-media/<contentHash>/opaque.webm` (and decoupled
`assets/.prepared-media/<alphaContentHash>/alpha.webp`, including optional `maskAlphaWebp`
luminance sidecars for external grayscale mask Video Assets so picture bytes are reused unchanged
when only the mask changes) with physical-asset-keyed `videos[]` entries and private `samples[]`
duration metadata in `assets/.prepared-media/manifest.json`. Direct Stage video filtering
(`linear` / `nearest`) is strictly a draw-time sampler choice and triggers zero re-encodes.
PQ/HLG BT.2020
video is tone-mapped through zimg linear-light float processing before 8-bit BT.709 output;
unrecognized HDR primaries/matrix are rejected.
Embedded source audio is detected only for the authoring warning; Animation remains
visual-only. The private representation is not an authored/public schema commitment.

Authored Test execution uses the same prepared-media manifest as runtime-package export.
The native CLI forwards it to the native headless and UI Test runners,
including suite preflight and cached direct-native execution. These runners must admit the same
prepared video motions as exported packages, rather than treating a video-backed Project as
runnable without its private prepared-media catalog.

```sh
noveltea --json media-tool check
```

This Project-independent, read-only command returns the executable, bundled/external selection,
version, and bundled release. Missing/unexecutable tools, a wrong bundled version/configuration, or
missing AV1/VP9 encoders or local-file/pipe protocols return exit code 6 with a `media.tool` diagnostic.
The command itself remains a read-only diagnostic. Canonical video preparation is invoked by the
runtime-artifact/focused-preview pipelines rather than by `media-tool check`.

Set `NOVELTEA_FFMPEG` to an **absolute executable path** for a developer/distro/modified external
build. External builds must identify as FFmpeg and provide the required encoders/protocols, but need
not match the official version or license configuration. There is no automatic PATH fallback. Official
package qualification clears this override so a local tool cannot mask a broken bundle.

For offline builds, `NOVELTEA_FFMPEG_ARCHIVE` names a downloaded release archive. This build-only
input still has to match the checked-in archive hash; it is not an arbitrary-tool override.

## Verification

Focused tests cover resolver relocation on the three desktop hosts, explicit external selection,
identity/configuration/capability failures, admitted target selection, and checksum rejection.
The CLI build checks actual relocated tool identity on each native host. Native
physical preparation certification exercises the actual color and alpha artifacts
and package output; independent media qualification exercises encoding/decoding
and pixel oracles. Full Windows/macOS executable smokes require their native release runners.
Host-tool installation itself is automation-only. The video preparation/runtime integration is
manually exercisable in Feature Lab's World Composition `opaque-video-animation` check; its original
synthetic MP4 includes embedded AAC specifically to expose audio-ignore warning regressions.
