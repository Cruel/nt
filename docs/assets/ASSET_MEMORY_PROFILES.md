# Asset memory profiles

How much memory loaded assets may use, and what happens when they need more. Each export profile and each
Play session resolves to one policy.

## The ceilings

A policy has seven byte values:

| Kind | Ceilings |
| --- | --- |
| Total loaded assets | prepared CPU, GPU, audio |
| Warm assets, loaded early because they may be needed soon | prepared CPU, GPU, audio |
| Work in progress | temporary |

Warm ceilings are byte counts, not percentages of the totals. Zero is valid and turns off early loading for
that kind of memory.

The numbers are NovelTea's own accounting, not process memory or driver totals. Source entries use the
prepared CPU ceiling. The compressed Web package stays in memory outside this accounting, because it is the
archive the assets are read from.

## Presets

There are three presets, Low, Balanced and High, for each of Desktop, Android and Web. Windows, Linux and
macOS share the Desktop values. Balanced is the default.

The values are written out in three places, and must match:

- `measured_budget()` in `engine/src/assets/asset_residency_manager.cpp`
- `measuredAssetMemoryDefaults` in `editor/src/shared/project-schema/platform-export-contracts.ts`
- each platform's preset table in `tools/editor_tool/native_cli_platform_stage.cpp`

[Asset memory measurements](../archive/reports/ASSET_MEMORY_MEASUREMENTS.md) explains how they were chosen.

## Project policies

A Project can define named policies under `/export/assetMemoryPolicies`. Each has a stable ID, a unique name,
one preset as its base, and optional byte overrides.

- A policy is based on a preset, never on another policy.
- A value that is not overridden follows the preset for the target platform.
- An override is the same byte count on every platform.
- Totals must be positive, `temporaryBytes` at least 1 MiB, and each Warm value no higher than its total on
  every supported platform.
- An unknown policy, or a duplicate ID or name, is an authoring error. A policy cannot be deleted while an
  export profile uses it.
- `player.json` and the deployment manifest hold only the resolved numbers, never policy IDs.

## What happens under pressure

`AssetResidencyManager` applies the same rules in threaded and cooperative builds.

- **Pinned** assets are in use and are never evicted. **Warm** assets have a prefetch interest. **Cold**
  assets are only kept for reuse.
- Demand evicts Cold assets first, then Warm ones. It may go over the ceiling when everything left is pinned
  or one required asset is too large.
- 3D models and their textures are the exception. They never go over: a request that
  cannot fit fails with `assets.strict_residency_over_budget`.
- Prefetch may evict Cold assets, but never other Warm ones. It is refused if it would pass a total or a Warm
  ceiling.
- Releasing the last pin applies the ceilings again.
- The temporary ceiling limits preparation work that runs at the same time. One asset larger than the whole
  ceiling may still be prepared, but only alone. An oversized prefetch waits for that instead of being
  dropped. Ordinary prefetch that does not fit is refused.
- Every prepared asset goes through asynchronous requests and leases. Do not add a synchronous path that
  skips the accounting.

A policy can change while running. The new policy applies at once and evicts what it can, keeps pinned assets
and running work, and restarts the profiler's high-water marks. This succeeds even if usage is still above
the new ceiling.

## Checking a change

- `noveltea_asset_tests '[residency-matrix]'`: admission, eviction and temporary memory
- `platform-export-contracts.test.ts` in `editor/src/renderer/test/`: presets, policies and validation
- `MemoryPolicyResolved` telemetry and the player's startup log show the policy in use.
