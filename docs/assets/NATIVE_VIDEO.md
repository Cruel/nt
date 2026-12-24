# Prepared video playback

<!-- not-in-repo: build/ -->

How a prepared video becomes a texture on native and Web players, with or without transparency.
Preparation and packaging are in [Animation](../engine/ANIMATION.md),
[Media tools](../editor/MEDIA_TOOLS.md) and [Package export](../runtime/PACKAGE_EXPORT.md). Full-screen
movies with sound are in [Cinematic playback](../runtime/CINEMATIC_PLAYBACK.md), and use the same picture
decoding.

## The prepared files

Each motion is one VP9 WebM file (`opaque.webm`) without sound. A transparent video also has one lossless
animated WebP file (`alpha.webp`) holding its alpha mask. There are no PNG frames and no other fallback
format. Missing or unsupported media fails with a typed diagnostic.

`PreparedBrowserVideo` in `engine/include/noveltea/core/compiled_package.hpp` describes this file for native
players too, despite its name. It is not a second contract.

## Where the code is

| Work | Code |
| --- | --- |
| Stream timing, held samples, pairing of color and alpha | `PreparedVideoStream` in `engine/src/world_presentation.cpp` |
| WebM reading and decoding | `engine/src/media/native_video_decoder.cpp`, `webm_packets.hpp` |
| Choice of hardware decoder | `engine/src/media/native_video_hardware.cpp`, one file per platform beside it |
| Alpha decoding and GPU pages | `engine/src/media/animated_webp_alpha.cpp`, `video_alpha_session.cpp` |
| Native GPU conversion and sessions | `engine/src/render/bgfx/native_video_texture.cpp` |
| Web decoding and upload | `engine/src/render/bgfx/web_video_texture.cpp`, `web/video_texture.js` |
| Alpha drawing | `engine/src/render/bgfx/bgfx_geometry_submission.cpp`, `engine/shaders/bgfx/fs_video_alpha.sc` |
| Alpha preparation | `tools/project_authoring/native_runtime_media.cpp`, `tools/editor_tool/tooling_alpha_encoder.cpp` |

## Timing

- NovelTea's gameplay or unscaled clock selects the sample. A backend clock, the end of the stream or the
  arrival of a decoded frame never advances gameplay.
- The last complete sample stays visible until the next one is published. A late forward sample is still
  published. A loop or rewind makes the pending result obsolete.
- Readiness needs the exact sample asked for, not merely a late one.
- Publishing a picture, or starting a finite motion, needs only its first or marker sample and its Material.
  A finite motion completes when its real end sample is shown. If that sample fails, the operation fails.
- Hiding an occurrence cancels its pending work without changing its playback position. Showing it again
  samples the current time.
- A sample that fails for good is reported once. It is not retried every frame.
- A stream cannot outlive its asset source. Using it after the source generation changes is a typed failure.

## Native decoding

Linux tries NVIDIA NVDEC, then VA-API. macOS uses VideoToolbox, Windows uses hardware Media Foundation
transforms with D3D11, and Android uses hardware MediaCodec. If none can handle the stream, libvpx decodes
the same file in software.

- Hardware is optional. A missing GPU or driver must select libvpx and never fails a build or test.
- NVIDIA drivers are loaded only when present. NovelTea ships no CUDA dependency.
- Once an occurrence has published a sample, a hardware error is final. Do not switch decoders silently.
- Platform code uses status values, not C++ exceptions or RTTI.
- The selected decoder and the reason for a software fallback appear in
  [developer debugging](../runtime/DEVELOPER_DEBUGGING.md).

Decoded frames are copied to the CPU as YUV planes. bgfx uploads them and converts to RGBA with the
`video_yuv` shader, in views that run before drawing. This is not zero-copy.

## Web decoding

Each active occurrence keeps one paused `<video>` element. JavaScript seeks it, then uploads the frame
straight into a WebGL texture. There is no canvas extraction and no software fallback.

- At most two seeks run at once, with a bounded queue and a timeout.
- Cancelling drops the callback before its WASM memory is released.
- All WebGL work runs on the renderer thread. bgfx does not delete textures it did not create, so they are
  deleted after bgfx has finished with its handle.
- Seek time depends on the browser and device. It is not guaranteed to be real time.

## Memory and ownership

- The encoded source and the first decoded sample are shared and cached normally.
- Each active occurrence owns its decoder and two output surfaces, plus three plane textures on native. Its
  first allocation carries the whole cost, and later samples hold that lease.
- Later samples are not cached. The last release retires them, so loops do not build up history.
- Never upload into the surface on screen, even when a result is discarded.
- A held sample, or a repeated request for the same packet, reuses its texture without another upload.
- The source lease comes before decoding, and decoder memory goes through the usual
  [temporary reservation](ASSET_MEMORY_PROFILES.md). Its priority follows the parent request.

Limits are in `webm_packets.hpp`, `native_video_decoder.cpp` and `web_video_texture.cpp`: 128 MiB per file and
8192 pixels per side, among others. The file must hold one VP9 track, start with a keyframe at time zero, and
use 8-bit 4:2:0 color. These are safety limits, not support for old formats.

## Transparency

- Color and alpha are published together. If either is late, the previous pair stays visible.
- If alpha is required but missing, nothing is drawn. Never draw the video as opaque instead.
- Alpha pages use three GPU textures per occurrence. A page is uploaded only when it changes, and never over
  one still in use.
- One mask that never changes is a still WebP. The color motion supplies its duration.
- The displayed alpha is kept on the CPU for `visual-alpha` hit testing. It is not authored separately.
- An authored Engine2D Material runs first, then the renderer multiplies its premultiplied output by the
  mask. `tools/editor_tool/shader_compiler.cpp` adds this step when compiling the Material, using sampler
  stage 13, which authors cannot use.
- An external mask can replace the embedded one. See [Animation](../engine/ANIMATION.md).

Preparation reads color and alpha from the same immutable copy of the source, and their sample times must
match. It decodes the finished WebP with the runtime's own `AnimatedWebpAlpha` reader and checks coverage and
timing before publishing. It needs an FFmpeg with `libwebp_anim`, which the pinned toolchain includes. The
compressed result is capped at 128 MiB, but FFmpeg's working memory is not, so profile very long videos.

## Checking a change

Unit tests, by target and tag:

- `noveltea_asset_tests '[native-decoder]'`: decoding, seeking, independent occurrences, bad files
- `noveltea_asset_tests '[video]'`: also readiness, finite playback and memory
- `noveltea_render_backend_tests '[video]'`: alpha pages, hit testing, Stage video
- `noveltea_native_video_texture_smoke`: real GPU conversion, held samples, surface reuse, alpha pages. CTest
  uses `xvfb-run` when available.
- `node tests/web/video_texture_tests.mjs --request-build-dir build/web-debug`: WebGL colors, seeks,
  cancellation and failures. Set `NOVELTEA_WEB_SMOKE_ANGLE_BACKEND=gl` to use a real GPU.

Whole-package checks need the standalone CLI, an optimized Web player, a Linux debug player and the Feature
Lab models (`python3 scripts/fetch-test-models.py --offline --feature-lab`):

- `node scripts/certify-video-package-scenarios.mjs --web --native`: frame rates, retiming, languages, source
  changes, HDR and a corrupt source. Use `--scenario <label>` for a subset.
- `node scripts/certify-transparent-video-package-scenarios.mjs --web --native`: the same path with alpha and
  an authored Material. Use `--package-only` to skip the players.

Use an optimized Web build to judge playback. Seeks in a debug build can be slow enough to skip samples.

### NVIDIA hardware

`[nvdec]` in `noveltea_asset_tests` is skipped unless it gets a test file. Use these VP9 settings, because
FFmpeg's defaults differ from prepared media, and very small videos are refused by the hardware:

```sh
ffmpeg -f lavfi -i 'testsrc2=size=256x144:rate=24' -frames:v 36 \
  -c:v libvpx-vp9 -pix_fmt yuv420p -lossless 1 -threads 1 \
  -row-mt 0 -lag-in-frames 0 -auto-alt-ref 0 -g 30 /tmp/nt-nvdec.webm
ffmpeg -c:v libvpx-vp9 -i /tmp/nt-nvdec.webm \
  -pix_fmt yuv420p -f rawvideo /tmp/nt-nvdec.yuv
NOVELTEA_NVDEC_TEST_WEBM=/tmp/nt-nvdec.webm \
NOVELTEA_NVDEC_TEST_I420=/tmp/nt-nvdec.yuv \
  build/linux-debug/tests/noveltea_asset_tests 'native NVIDIA NVDEC*'
```

VA-API, VideoToolbox, Media Foundation and MediaCodec have not been exercised on real devices by these tests.
Check them on the platform before claiming hardware support.
