# Asset memory measurements

Measurements behind the built-in asset memory ceilings, moved from
[Asset memory profiles](../../assets/ASSET_MEMORY_PROFILES.md) in December 2026. Current values are in the code
listed there. The percentage conversion described below was never connected to Project loading.

## Measurement Evidence

The baseline was measured on the production texture, material, font, and audio representations and
repository fixtures on 2026-07-23. The deterministic measurement inputs are:

| Representative unit | Resident or transient bytes | Derivation |
| --- | ---: | --- |
| 3840 x 2160 RGBA8 texture with full mip chain | 44,236,220 GPU | Sum of the finalized mip levels produced by `TexturePreparationTask` |
| 1920 x 1080 RGBA8 texture with full mip chain | 11,058,620 GPU | Same finalized mip calculation |
| 2560 x 1440 RGBA8 texture with full mip chain | 19,660,652 GPU | Same finalized mip calculation |
| 1024 x 1024 RGBA8 texture with full mip chain | 5,592,404 GPU | Same finalized mip calculation |
| 30 seconds decoded at 48 kHz, stereo, float32 | 11,520,000 audio | Exact decoded-cache representation |
| One resident long-form stream source | 768,000 audio | Two one-second 48 kHz stereo float32 decode pages |
| Sandbox long-form MP3 | 1,034,031 source | `apps/sandbox/assets/audio/cello-loop.mp3` |
| Sandbox notification MP3 | 36,864 source | `apps/sandbox/assets/audio/notification.mp3` |
| System UI font source | 139,764 source/transient | `engine/assets/system/fonts/LiberationSans.ttf` |

The texture figures are finalized residency, not estimates. Temporary texture admission remains based
on the loader's conservative source-plus-decode/mipmap estimate. A single preparation whose own peak
working set exceeds the temporary ceiling may be admitted serially for either Demand or Prefetch; the
ceiling limits concurrent transient work rather than making a large asset categorically ineligible for
speculation. If an individually oversized prefetch encounters active temporary work, it remains queued
until it can run exclusively. Ordinary speculative preparation that fits individually but would exceed
the aggregate ceiling because other preparation is active may still be rejected.

Prepared-CPU, audio, and temporary-preparation capacities remain the fixture-derived envelopes selected
by rounding representative units to MiB boundaries. Their Warm CPU/audio ceilings also preserve the
previous effective percentage-derived byte capacities exactly. Temporary preparation remains a
concurrency/transient ceiling; it is intentionally not enlarged to match any long-lived Warm cache, and
an asset larger than that ceiling is serialized rather than excluded from prefetch solely because of
its individual preparation peak.

GPU Warm capacity is now an independently selected absolute ceiling sized for multi-Room visual
speculation: Desktop uses 512 MiB / 1 GiB / 2 GiB for Low / Balanced / High, while Android and Web use
256 MiB / 512 MiB / 1 GiB. At the measured 44,236,220-byte 4K RGBA8+mips unit, those ceilings can hold
roughly 12 / 24 / 48 such textures on Desktop and 6 / 12 / 24 on Android/Web before smaller assets and
other residency costs are considered.

The total GPU residency envelopes add the previous full GPU residency ceiling to each new Warm GPU
ceiling. This deliberately preserves the formerly measured GPU pool as non-Warm headroom for pinned or
current presentation plus ordinary Cold-cache reuse instead of inventing a new cross-domain multiplier:
Desktop keeps 128 / 256 / 512 MiB of such headroom, Android keeps 96 / 192 / 384 MiB, and Web keeps
64 / 128 / 256 MiB. Consequently the resolved GPU totals are 640 MiB / 1.25 GiB / 2.5 GiB on Desktop,
352 MiB / 704 MiB / 1.375 GiB on Android, and 320 MiB / 640 MiB / 1.25 GiB on Web.

The historical percentages remain measurement provenance only. During legacy Project load, an explicit
percentage-authored custom policy is converted using the totals that applied to that policy. GPU
migration retains the pre-recalibration built-in denominator (Desktop 128 / 256 / 512 MiB, Android
96 / 192 / 384 MiB, Web 64 / 128 / 256 MiB for Low / Balanced / High) unless the policy explicitly
overrides its GPU total. This preserves the historical effective Warm GPU bytes even though current
built-in total residency uses the recalibrated envelope. If one legacy named policy is referenced by
target families whose equivalent absolute values differ, loading splits that policy deterministically
and rewrites those profile references so each target keeps its prior effective capacity. The
independent CPU/audio ceilings continue to admit at least two long-form stream page sets in every
preset, a 30-second decoded representative clip from Android Balanced/Desktop Balanced/Web High
upward, and multiple such clips in each High native profile. These are capacity ceilings, not
reservations or promises that all listed units will be requested simultaneously.

## Resolved Defaults

All values below are bytes. Built-in Warm values are fixed absolute ceilings.

| Target | Preset | Prepared CPU | GPU | Audio | Temporary | Warm CPU | Warm GPU | Warm audio |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Desktop | Low | 67,108,864 | 671,088,640 | 33,554,432 | 33,554,432 | 13,421,772 | 536,870,912 | 6,710,886 |
| Desktop | Balanced | 134,217,728 | 1,342,177,280 | 67,108,864 | 67,108,864 | 40,265,318 | 1,073,741,824 | 20,132,659 |
| Desktop | High | 268,435,456 | 2,684,354,560 | 134,217,728 | 134,217,728 | 107,374,182 | 2,147,483,648 | 53,687,091 |
| Android | Low | 50,331,648 | 369,098,752 | 25,165,824 | 25,165,824 | 7,549,747 | 268,435,456 | 3,774,873 |
| Android | Balanced | 100,663,296 | 738,197,504 | 50,331,648 | 50,331,648 | 25,165,824 | 536,870,912 | 12,582,912 |
| Android | High | 201,326,592 | 1,476,395,008 | 100,663,296 | 100,663,296 | 70,464,307 | 1,073,741,824 | 35,232,153 |
| Web | Low | 33,554,432 | 335,544,320 | 16,777,216 | 16,777,216 | 3,355,443 | 268,435,456 | 1,677,721 |
| Web | Balanced | 67,108,864 | 671,088,640 | 33,554,432 | 33,554,432 | 13,421,772 | 536,870,912 | 6,710,886 |
| Web | High | 134,217,728 | 1,342,177,280 | 67,108,864 | 67,108,864 | 40,265,318 | 1,073,741,824 | 20,132,659 |

Windows, Linux, and macOS use the Desktop row. Missing profile data resolves to the target's Balanced
row.
