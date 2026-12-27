# Assets, Audio and Media

## Owns / does not own

Owns getting files into the running game: loading, memory, audio playback, video decoding and what a runtime
package contains.

Folders: `engine/src/assets/`, `engine/src/media/`, `engine/src/audio/`, their headers in
`engine/include/noveltea/`, and `engine/src/runtime_audio_adapter.cpp`.

Does not own:

- **When a sound or video plays:** [runtime](../runtime/OVERVIEW.md).
- **Drawing, and 3D models:** [rendering](../rendering/OVERVIEW.md).
- **Fonts and text:** [text](../rendering/TEXT_IMPLEMENTATION.md).
- **How records are written and checked:** [records](../engine/OVERVIEW.md). Asset and Animation records are
  linked below.
- **Exporting a game:** [export](../editor/export/EXPORT_AND_PACKAGING.md) and
  [platforms](../build/PLATFORM_EXPORT_SUPPORT.md).

## How it works

A **record** names a file and gives it an ID. Preparation turns source files into what the player needs. A
**request** loads one of them, and a **lease** keeps it in memory.

1. The editor or CLI imports a file and creates an Asset record.
2. Preview, Play and export run the native compiler (`tools/project_authoring/`). Runtime preparation
   also prepares media and models.
3. The files are mounted as `project:/`, from an `.ntpkg` or a staged folder. `AssetManager` reads them through
   `AssetSource`.
4. `RuntimePresentationBridge` gives each new picture to `MandatoryAssetGate`, which requests everything it
   needs.
5. The request system runs loading jobs in small steps. `AssetResidencyManager` accounts for memory and evicts.
6. When every lease is ready, the picture is published. The old one stays until then.
7. Audio operations go to `RuntimeAudioAdapter`, which gets a lease and plays it through `AudioSystem`. Videos
   are decoded per occurrence and sampled by the presentation clock.
8. Flow prediction starts requests early, within the Warm memory limits.

## Main files

Loading, in `engine/src/assets/`, with request types in `engine/include/noveltea/assets/`:

- `asset_manager.cpp`: mounts, typed requests, leases
- `asset_request_orchestrator.hpp` (header only): shared jobs, promotion, cancellation
- `asset_residency_manager.cpp`: memory policy, admission, eviction
- `structured_prefetch.cpp`: what a picture depends on, and prefetch planning
- `mandatory_asset_gate.cpp`: waiting, publishing, rollback
- `zip_asset_source.cpp`: reading packages

Audio:

- `engine/src/runtime_audio_adapter.cpp`: operations, tracks, language, filters
- `engine/src/audio/audio_system.cpp`: backend-neutral playback
- `engine/src/audio/miniaudio/`: decoding, streaming, mixing, filter effects

Video:

- `engine/src/media/`: VP9 and alpha decoding, hardware decoders
- `engine/src/cinematic_video_host.cpp`: movies with sound
- Timing, upload and drawing are listed in [Prepared video playback](NATIVE_VIDEO.md#where-the-code-is)

Preparation and packages:

- `tools/project_authoring/native_runtime_media.cpp`: encoding video and audio
- `tools/project_authoring/native_runtime_artifact.cpp`: choosing what a package contains
- `engine/src/core/package_export.cpp`, `compiled_package.cpp`: writing and checking packages

## Common changes

### Make a picture wait for a new dependency

1. Add it to the collector in `structured_prefetch.cpp`, for the snapshot and for Flow prediction.
2. Read its lease where the backend prepares the picture. Never load it there.
3. Make sure the package includes the file (`native_runtime_artifact.cpp`), and the focused preview too
   (`native_focused_preview_preparation.cpp`).
4. Test in `structured_prefetch_tests.cpp` and `mandatory_asset_gate_tests.cpp`.

### Add a type of loaded asset

1. Add the request, asset and loader interface to `typed_assets.hpp`, and its key to `asset_cache_keys.hpp`.
2. Add bind, request and prefetch functions to `AssetManager`.
3. Add it to the request variants in `structured_prefetch.hpp` and `mandatory_asset_gate.cpp`.
4. Write the loader in the adapter that owns the backend, such as `bgfx_typed_asset_loader.cpp`. Report its
   real memory cost.

### Support another file extension

1. Make sure players can decode it or prepare a supported format. Import checks sound and video with FFmpeg, which players do not have. See
   [the audio formats](LOADING_AND_RESIDENCY.md#audio).
2. Change `authoring-assets.ts` (`editor/src/shared/project-schema/`) and `kind()` in
   `tools/editor_tool/tooling_native_project_asset.cpp` together.
3. Update the MIME types and signatures in `asset-import-service.ts`, `project-asset-audit-service.ts` and
   `project-original-asset-service.ts` (`editor/src/main/services/`).

### Change an audio filter, or add one

1. Edit the parameters and limits in `engine/include/noveltea/core/audio_filter_parameters.hpp`, and the sound
   in `audio_filter_chain.hpp`.
2. Update `audio_filter_codec.hpp` and `save_state_codec/presentation_codec.cpp` (`engine/src/core/`).
3. Update `bind_runtime_capabilities.cpp` and [the Lua contract](../runtime/LUA_RUNTIME.md).
4. Update `authoring-audio.ts`, `compiled-project.ts` and `AudioFilterFields.tsx` in the editor.
5. For a new kind, search for `AudioFilterKind::Reverb`. Several files list every kind.

### Change memory limits or eviction

Follow [Asset memory profiles](ASSET_MEMORY_PROFILES.md). The preset values are written out in three places.

### Change video quality, encoding or the cache

Follow [Video preparation](../editor/MEDIA_TOOLS.md).

### Add a file to the package

1. Add it in `native_runtime_artifact.cpp` or `native_runtime_physical.cpp`.
2. Check it in `compiled_package.cpp` and its codec, and reject it when it is missing or wrong.
3. Follow [Runtime packages](../runtime/PACKAGE_EXPORT.md).

## Rules

- Load through asynchronous requests and keep the lease. Never add a synchronous path or play from a raw file
  path.
- Publish a complete set of assets, or keep the old one.
- Prefetch is optional. It never blocks a picture or changes gameplay.
- Create and destroy GPU, font and audio backend objects only on the owner thread. The audio callback never
  opens, decodes, allocates or waits.
- NovelTea's clocks drive video and animation. A decoder never does.
- Never unpack a whole package into memory or into the Web file system.
- Players never contain FFmpeg, source videos or raw glTF files.
- Authored records name Assets, never prepared files or codecs.
- Keep bgfx, RmlUi, Lua and miniaudio types out of `engine/src/assets/`. SDL is used there only to open files.
- A new way to find an asset needs an owner, path checks, export support and editor diagnostics.

## Testing

Build and run what you touched, as described in [Build and Verify](../build/BUILD_AND_VERIFY.md):

- `noveltea_asset_tests` (`tests/assets/`): requests, memory, publishing, prefetch, packages, audio loading,
  video decoding
- `noveltea_host_tests`: the audio adapter, backend and filters
- `noveltea_render_backend_tests`: video on Stages, alpha
- `noveltea_content_tests`: package contents and player config
- `noveltea_asset_telemetry_tests`: telemetry
- Video, FFmpeg and whole packages: see the documents below

## Read more

- [Loading and residency](LOADING_AND_RESIDENCY.md): requests, textures, publishing, prefetch rules
- [Asset memory profiles](ASSET_MEMORY_PROFILES.md): limits, presets, eviction
- [Audio playback](../runtime/AUDIO_PLAYBACK.md): loops, filters, ducking, seeking, language changes
- [Prepared video playback](NATIVE_VIDEO.md): decoding, timing, transparency
- [Video preparation](../editor/MEDIA_TOOLS.md): encoding, cache, FFmpeg
- [Cinematic playback](../runtime/CINEMATIC_PLAYBACK.md): movies with sound and subtitles
- [Runtime packages](../runtime/PACKAGE_EXPORT.md): package contents, opening, `player.json`
- [Asset records](../engine/ASSET.md): kinds, import, attachments, variants
- [Animation and Stage video](../engine/ANIMATION.md): motions, markers, playback controls
