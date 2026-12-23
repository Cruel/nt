# Asset Profiler

The profiler records how the running game loads assets, how much memory they use and how well prefetch
predicted them. The **Asset Performance** panel in Play shows the result.

It only observes. Nothing in it may change scheduling, prefetch, eviction, loading gates or correctness, or
load assets by itself.
How loading and memory work is in [Loading and residency](../../assets/LOADING_AND_RESIDENCY.md).

## Where it is

The engine side is compiled only when `NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER=1`. The presets that set it
are `linux-debug-editor-profiler`, `linux-release-editor-profiler` and `web-editor-preview`. Players
contain none of it.

| File | Role |
| --- | --- |
| `engine/src/core/editor_asset_profiler_service.cpp` | Session, change history, inventory, memory points |
| `engine/src/core/editor_asset_profiler_json.cpp` | The JSON sent to the editor |
| `engine/include/noveltea/core/asset_telemetry.hpp` | `AssetTelemetrySink`, events, `AssetProfilerSnapshot`, `AssetProfilerDelta` |
| `editor/src/shared/asset-profiler-protocol.ts` | The same shapes in TypeScript, with a strict validator |
| `editor/src/renderer/asset-profiler/` | Polling controller, store and panel |

The service and the simpler `AssetTelemetryRecorder` both receive events through `AssetTelemetrySink`.
`EngineTooling::asset_profiler_snapshot()` and `asset_profiler_delta()` return data that owns everything it
holds, so callers may keep it. Record from any thread, but capture only on the engine owner thread.

## Snapshots and deltas

- A **snapshot** holds the current state, the complete inventory and the retained changes.
- A **delta** holds the current state and the changes after a given sequence number. If those changes have
  already been dropped, it sets `historyGap` and includes a replacement inventory.
- A wrong session, or a sequence newer than the session's latest, is a typed failure. The controller
  recovers by asking for a full snapshot, so it is not shown as an error.
- Both carry `activePrefetchGeneration`. Read the current plan from there, never from the history, because
  the history may have dropped it.

The history keeps the newest 8,192 changes. Prediction detail also has a 4 MiB budget, although one
oversized newest generation is allowed. Dropping changes raises `lostChangeCount`; the cumulative totals
stay complete. The editor store applies the same two limits. Nothing is saved to the Project or settings.

`retain_in_profiler_history()` decides which telemetry events are kept. Request, start, pin and cache
events are not, because they would fill the history. A new event kind has to be added there and to the
TypeScript validator.

## Prediction

Each prefetch generation records the exact plan the runtime used: the candidates, why each was predicted,
its cost, what was rejected, and where prediction had to stop. The panel must show that plan and never
compute its own from Project data.

A demand for an asset ends in one of four ways:

- **used**: it takes the first lease on an entry that prefetch had finished loading
- **late**: matching prefetch work was still running
- **miss**: there was no matching entry or work
- **unused**: the entry was evicted or invalidated before anything asked for it

An `opaque-prediction-miss` marks a missed asset that came after a point prediction could not see past. It
is reported only when exactly one such point fits; otherwise the cause would be a guess. It is advice, not
a Project diagnostic. The panel can offer to add a prefetch hint, but never adds one by itself.

The panel also shows the compiled prediction index (`useNativeFlowPrediction()`). It comes from validation
of the current working Project and is missing until that succeeds. Only `prefetchHints` are authored; the
index is never written back.

## Memory figures

- Source, prepared CPU, audio, temporary and managed GPU bytes come from `AssetResidencyManager` and are
  exact. Asset RAM is source + prepared CPU + audio at one instant, and its peak is the highest such sum.
- Texture and render-target bytes are bgfx estimates, sampled at most once a second. Total GPU is their sum.
  Managed GPU bytes are part of that total, so do not add them again.
- An unavailable estimate is `null`, never zero. If either part is missing, so is the total.
- Prepared CPU, GPU and audio each have a Warm limit. Source and temporary bytes do not.
- At most one memory point is recorded per frame, and only when something changed.

## Transport

The preview exports `noveltea_asset_profiler_snapshot` and `noveltea_asset_profiler_delta`
(`apps/editor_preview/editor_preview_app.cpp`). `web/widget.html` advertises `asset-profiler-v1` only when
both exist, and Play polls only when it sees that capability. The messages follow the
[preview protocol](ENGINE_PREVIEW_COMMUNICATION.md).

- Send every 64-bit number as an unsigned decimal string, because JavaScript numbers lose precision.
- Send enums as lowercase kebab-case strings, never as C++ ordinals.
- The validator rejects unknown and missing keys. Change `editor_asset_profiler_json.cpp`,
  `asset-profiler-protocol.ts` and the fixture `editor/src/renderer/test/fixtures/asset-profiler.ts`
  together.

The controller polls only while the panel is visible, with one request in flight and 500 ms between them.
Hiding the panel stops polling but keeps the engine session. Replacing or closing the preview clears the
editor's state.

## Testing

- `noveltea_asset_telemetry_tests`: engine events, memory, inventory, outcomes and JSON
- `noveltea_editor_asset_profiler_stress`: timing and size with a full history. It runs only in the
  `linux-release-editor-profiler` preset.
- `tests/cmake/editor_asset_profiler_build_policy.cmake`: the profiler is left out when disabled
- `editor/src/renderer/test/asset-profiler-*.test.ts` and `asset-performance-panel.test.tsx`: validator,
  polling, store and panel
