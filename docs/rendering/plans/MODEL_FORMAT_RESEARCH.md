# Model Foundation research notes

These notes inform the [3DA interview](../../archive/plans/SPATIAL_PRESENTATION_ROADMAP.md#spec-3da--model-foundation).
They record source review and isolated compilation checks. No dependency has been admitted or benchmarked.

## Open model sources

[glTF 2.0](https://github.com/KhronosGroup/glTF/blob/main/specification/2.0/Specification.adoc)
lets a DCC tool, a procedural generator or an agent supply the same asset. A GLB simplifies
transfer. A JSON glTF file can make a generator's output easier to inspect. In both cases
native inspection should expose scenes, hierarchy, target names, clips, materials, dependencies
and diagnostics so an agent can identify a door without guessing its array index. Source scripts
and working files can accompany a Model Asset as [Asset Attachments](../../engine/ASSET.md#first-class-attachments).

[cgltf](https://github.com/jkuhlmann/cgltf) offers in-memory parsing and accessor helpers.
Evaluation should keep file resolution in NovelTea, check counts and byte ranges before
allocation, and validate the supported subset independently of parser success. Neither source
names nor array positions alone guarantee durable identity across exports.

## Animation evaluation (Ozz Animation)

[Ozz 0.17.0's glTF importer](https://github.com/guillaumeblanc/ozz-animation/blob/0.17.0/src/animation/offline/gltf/gltf2ozz.cc#L508-L565)
can import an unskinned scene by using its hierarchy as a skeleton. Rigid animation is feasible.
Three differences matter when deciding whether to adopt the stock conversion path.

- The importer [fills absent channels with rest values](https://github.com/guillaumeblanc/ozz-animation/blob/0.17.0/src/animation/offline/gltf/gltf2ozz.cc#L640-L694).
  Preserve the original set of written channels independently. A clip rotating a lid must
  leave a concurrent translation of that lid intact. Resolve source indices before conversion
  since the importer matches by name and glTF permits duplicates.
- The importer [approximates steps with adjacent keys and resamples cubic curves](https://github.com/guillaumeblanc/ozz-animation/blob/0.17.0/src/animation/offline/gltf/gltf2ozz.cc#L153-L294).
  The [runtime sampler](https://github.com/guillaumeblanc/ozz-animation/blob/0.17.0/src/animation/runtime/sampling_job.cc#L396-L410)
  uses normalized linear quaternion interpolation. Compare large, unevenly sampled rotations,
  step boundaries and cubic extrema against [glTF interpolation](https://github.com/KhronosGroup/glTF/blob/main/specification/2.0/Specification.adoc#interpolation-slerp)
  at arbitrary seek times. Matching authored keys alone is insufficient.
- Ozz also offers [independent tracks](https://github.com/guillaumeblanc/ozz-animation/blob/0.17.0/include/ozz/animation/runtime/track.h#L99-L129)
  with step and linear modes. These can preserve sparse writes, but cubic conversion and the
  rotation interpolation choice still need an explicit fidelity policy.

A narrow alternative samples only the source channels present at a supplied time. It reuses
[existing quaternion math](../../../engine/src/core/spatial_math.cpp) and adds key lookup,
step selection and tangent-aware cubic interpolation with quaternion normalization.
Either approach needs NovelTea-owned target resolution, playback time, writer arbitration,
logical pose evaluation and persistence. Compare two instances with independent playheads
and a moving Input Region. Any shipped library must meet the
[runtime dependency policy](../../architecture/CXX_RUNTIME_DEPENDENCY_POLICY.md).

### Isolated runtime build check

The [0.17.0 source archive](https://github.com/guillaumeblanc/ozz-animation/releases/tag/0.17.0)
compiled in Release as static `ozz_base` and `ozz_animation` on Linux (GCC 13.3),
WebAssembly (Emscripten 6.0.0) and Android (NDK 28.2.13676358, arm64-v8a, API 24).
Each build produced 25 runtime objects. All 25 compile commands per target carried
`-fno-exceptions -fno-rtti` without positive overrides. The isolated builds used CMake
3.31.6, the `ozz_animation` target, and disabled tools, FBX, glTF importer, tests,
samples and how-tos. Upstream's [CMake project](https://github.com/guillaumeblanc/ozz-animation/blob/0.17.0/CMakeLists.txt#L1)
requires 3.30 while NovelTea declares 3.24. Account for this when choosing build integration.

These checks do not establish player link size, behavior, failure safety, offline conversion
or integrated policy compliance. In particular, [Ozz archive readers](https://github.com/guillaumeblanc/ozz-animation/blob/0.17.0/include/ozz/base/io/archive.h#L65-L75)
assume valid streams. A prepared clip loader must reject malformed counts, offsets, versions
and truncated data before any unchecked read or allocation. A hash alone cannot prove structure.

### Evaluator selection under consideration

The host can use cgltf once to resolve glTF nodes and sparse channel sets, then build
animation data from those resolved targets. A prepared clip identifies one evaluator.
The compiler derives runtime requirements from the prepared data, and a player template
advertises the evaluators it actually contains. A missing evaluator is a compatibility
error. Automatically sampling the same clip differently on different platforms would
change the logical pose used by moving Input Regions.

Share time, owner lifetime and command semantics where applicable. Keep the glTF pose,
channel mask and transform evaluation local to models. Other character presentation
systems may have independent pose and rendering contracts.

## Texture preparation

[GLB permits external images](https://github.com/KhronosGroup/glTF/blob/main/specification/2.0/Specification.adoc#glb-file-format-specification).
Self-contained input need not constrain the package layout. A candidate pipeline extracts
embedded and referenced images into the same export preparation path, preserves image usage
and sampler metadata, and resolves image slots to package resources through a closed mapping.
Account for color interpretation, alpha, mip policy and target format before sharing output.
Test that a compressed export neither decodes the source image nor carries a redundant copy.
The target format and fallback strategy belong to the shared texture work.

For interactive editing, native preparation can cache model data separately from each
image. [Focused preview](../../engine/ASSET.md#focused-editor-preview-staging) stages verified
resources for the selected document. [Play](../../../editor/src/main/engine-preview-server.ts)
uses prepared artifact file entries. They can consume the same prepared model bytes while
retaining independent staging and lease lifetimes. Source PNG/JPEG bytes can use the
ordinary image path for fast iteration, with an uncompressed GPU texture after decode.
[WebGL compressed textures](https://developer.mozilla.org/en-US/docs/Web/API/WebGL_API/Compressed_texture_formats)
require runtime format support. Only use a prepared block format when the preview renderer
and device support that exact format and color interpretation.

### Editor WebGL2 compatibility probe

Testing `noveltea texturec` against the Electron editor's WebGL2 context (ANGLE/D3D12 on an
NVIDIA RTX 5070 Ti) and NovelTea's Emscripten bgfx build established five constraints:

- **WebGL2 extensions vs. bgfx caps:** WebGL2 exposed `WEBGL_compressed_texture_s3tc`,
  `WEBGL_compressed_texture_s3tc_srgb`, `EXT_texture_compression_bptc`, and
  `EXT_texture_compression_rgtc` (no ETC2 or ASTC on desktop ANGLE). Through bgfx on Emscripten,
  `BC1` and `BC3` (both linear and sRGB) reported native support and uploaded KTX mip chains via
  `gl.compressedTexImage2D` with zero WebGL errors and preserved color/alpha. `BC7` reported
  unsupported in bgfx (`native=0, valid=0`) because bgfx's OpenGL backend gates BPTC on desktop
  `ARB_texture_compression_bptc` rather than requesting WebGL's `EXT_texture_compression_bptc`.
- **No Web CPU block-decode fallback:** The Emscripten build disables all `bimg` block decoders
  (`BIMG_CONFIG_DECODE_BC1..7=0`, `ETC2=0`, `ASTC=0` in `CMakeLists.txt`). A compressed payload
  whose format the host GPU lacks cannot be decoded on the Web client; an uncompressed fallback
  path remains necessary for hosts or headless CI without matching block-compression extensions.
- **Current runtime loader is RGBA8/R8-only:** `bgfx_typed_asset_loader.cpp` parses images to
  `bimg::TextureFormat::RGBA8`, generates CPU mips, and uploads `RGBA8` (or `R8` for Input Region
  masks). Direct compressed-container upload (KTX/DDS pass-through) is not implemented yet.
- **Encode cost vs. upload cost (2048x2048 PNG, `-m -q fastest`):**
  - `texturec` encode time: `BC1` ~176–194 ms (2.80 MB KTX), `BC3` ~194–198 ms (5.59 MB KTX),
    `RGBA8` ~169–175 ms (22.37 MB KTX), `BC7` >46 s (unsuitable for interactive preview caching).
  - Warm WebGL2 upload + draw of pre-built 12-mip KTX: `BC3` median ~5.3–6.3 ms vs. `RGBA8`
    median ~5.8–6.9 ms. Caching compressed textures saves 4x–8x VRAM and staging transfer and
    avoids client PNG decode/mip generation, rather than dramatically accelerating the GL upload
    call itself, while cold-encoding blocks first display by ~200 ms per 2K texture.
- **Dimension padding and CPU-sampled assets:** `texturec` pads non-multiple-of-4 images (for
  example `61x37` to `64x40`). Exact-pixel 2D assets, UI sprites, and CPU-sampled alpha or Input
  Region masks must retain exact dimensions and uncompressed/CPU-readable data rather than going
  through lossy block compression blindly.

## glTF scene selection and Stage import

A [glTF scene](https://github.com/KhronosGroup/glTF/blob/main/specification/2.0/Specification.adoc#scenes)
selects roots within one source. A NovelTea Scene is a narrative program. A possible one-time
import creates an editable 3D World Stage and references the selected model content. Matching
[spatial conventions](../../architecture/SPATIAL_STAGE_CONTRACTS.md#spatial-conventions)
allow local transforms and [camera](https://github.com/KhronosGroup/glTF/blob/main/specification/2.0/Specification.adoc#cameras)
poses to transfer. Confirm the active camera, viewport aspect, finite clipping range and
framing. An animated camera ancestor cannot be copied as a static pose without losing motion.

A single Model preserves clips spanning multiple roots. Splitting a scene into editable
objects requires an explicit way to reference just the selected geometry, apply each local
transform once and retain a single owner for every clip. A generated Stage can have its own
editing history. Reapplying source changes to edited Stage Nodes raises separate merge decisions.
