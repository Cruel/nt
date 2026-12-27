# Loading and residency

How a running game asks for assets, keeps them loaded and swaps them safely. Read this before changing a loader,
the request system, publication or prefetch. Memory ceilings are in
[Asset memory profiles](ASSET_MEMORY_PROFILES.md).

## Terms

- **Request:** asks for one asset by type and logical path. It ends as ready, failed or canceled.
- **Lease** (`AssetLease<T>`): keeps a loaded asset in memory while someone uses it.
- **Residency:** the accounting of what is loaded, in `AssetResidencyManager`.
- **Source generation:** a number that changes when the files behind `project:/` change. It is part of every
  cache key.
- **Owner thread:** the engine thread. GPU, font and audio backend objects are created and destroyed only there.

## Requests

`asset_request_orchestrator.hpp` in `engine/include/noveltea/assets/` runs every request.

- Equal requests share one job. Each caller keeps its own interest in it, and the job is canceled when the last
  one leaves.
- `AssetRequestReason` (startup, demand, prefetch) sets priority and what may be evicted.
  `AssetRequestUrgency` says whether the frame is blocked. They are independent: a preview sound is demand, but
  runs in the background.
- If a prefetch becomes needed, the same job is promoted. It never restarts.
- Preparation runs in small steps and reserves memory before each large allocation. Sizes come from the file
  header first, and unknown or overflowing sizes fail before anything is allocated.
- When several required jobs need more temporary memory, one goes first and the others wait. A canceled job
  frees its buffers before its reservation.
- `AssetManager::service_asset_progress_on_owner()` retries waiting requests every frame. Callers only watch
  the state, and must not add their own retry.
- Telemetry only watches. It must never change scheduling or eviction.

## Textures

- One texture is cached per path, mip chain and source generation. Model textures add their own wrap, filter
  and color space, and sRGB Material slots reuse that realization. Address mode and alpha interpretation
  belong to the draw, so they never split an upload.
- A request can also ask for CPU alpha coverage, for `visual-alpha` hit testing. If the texture is already
  loaded, only the missing data is added. The GPU texture is never uploaded twice.
- Put such needs on the typed request itself. Do not add a separate registry or depend on call order.
- Region mask and highlight textures have their own cache keys, and are never written to disk.
- Compression, resizing and conversion for delivery happen at export, not here.

## Audio

- Sound effects and UI sounds are fully decoded to 48 kHz stereo and charged at their real size.
- Music, Ambience and Voice are streamed. Each source keeps two seconds of decoded sound and its own reader
  into the package, never a copy of the whole file.
- The editor and CLI import WAV, FLAC, MP3, Ogg and M4A as Audio Assets. Players decode WAV, FLAC and MP3
  through miniaudio.
- Play and export convert Ogg (Vorbis or Opus) and M4A to FLAC with the bundled FFmpeg. The Project keeps
  the source files and Asset IDs. Packages include the prepared FLAC as a seekable entry.
- A playing sound holds its lease, so it cannot be evicted.
- Playback that gameplay waits for is held until its asset is ready. UI sound never blocks. If it fails to load
  or is no longer wanted, it is dropped with a diagnostic.

## Publishing a picture

Everything a new picture needs must be ready before it replaces the old one.

1. `MandatoryAssetDependencyCollector` (`structured_prefetch.cpp`) lists what the snapshot needs: images, masks,
   models, fonts, Materials with their shaders and textures, sounds and first video samples.
2. `MandatoryAssetGate` (`mandatory_asset_gate.cpp`) requests all of it and waits.
3. `MandatoryPublicationScope` opens a transaction with the complete set of leases. The backend builds its
   state from them.
4. Commit replaces the old set. Dropping the transaction, or a rollback, releases only the new one.

- If the source generation changes while waiting, the gate cancels the group, rebuilds the dependency list and
  starts again. Commit checks the generation once more, so an outdated set is never shown.
- Find a loaded asset by the key of its lease, not by the key recorded while collecting.
- The game and focused previews have separate scopes. One must never use, replace or cancel the other's leases.
- One previous set can be kept while a transition still draws it. It is released when no visual operation is
  active, so old sets never pile up.
- Only the publication scope may stage, commit or clear these sets.
- Sources supplied by the renderer, such as glyph atlases and `engine.draw_texture`, are not dependencies.

## Prefetch

[Flow prediction](../runtime/FLOW_PREDICTION.md) guesses what the game will need next.
`resolve_flow_prediction()` turns that into assets, and `PrefetchPlanner` ranks them and starts the requests.

- Prefetch is only an optimization. Missing, wrong or refused predictions never block a picture or change
  gameplay.
- This is the only path that loads early. Do not add another walker over Scenes or Rooms.
- Usefulness ranks before cost. Cost is estimated from package data, and nothing is loaded just to find its
  size.
- When the prediction changes, unchanged requests are kept and new ones start before old ones are released.
  An unchanged prediction does nothing.

## Special cases

- **Cursors:** Project cursors are loaded when the cursor list is set, and have no language variants. A Layout's
  `cursor: image(...)` is one of its dependencies. A cursor set from Lua loads in the background while the old
  one stays, and a failure falls back to the system cursor with a diagnostic.
- **Fonts:** ActiveText keeps its own font request and asks again after the Project or its fonts change.
- **Resource aliases:** `resources/aliases.json` is a separate low-level list, checked strictly by
  `resource_aliases.cpp`. It is not the same as an Asset's authored aliases.
- **Memory source:** `MemoryAssetSource` is for tests and tools. Never load a whole package into it.

## Watching it work

`EngineTooling::asset_profiler_snapshot()` gives the editor a read-only copy of requests, memory and jobs. See
[the asset profiler](../editor/preview/ASSET_PROFILER.md). Editor builds keep recent events. Players
keep only totals.
