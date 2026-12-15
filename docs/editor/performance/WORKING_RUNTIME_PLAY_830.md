# Working runtime Play cutover (#830)

## Feature Lab witness

Linux Debug native CLI, existing native authoring addon, Node 24.16.0,
AMD Ryzen 7 5700G, 310 records. Pinned FFmpeg was supplied through
`NOVELTEA_FFMPEG`. Measured with
`editor/scripts/benchmark-native-working-validation-transport.mjs` in `play`
mode on `tests/projects/feature-lab`. Times are preparation request wall time,
not time to first rendered frame. This is one witness run, not a latency budget.

| Request | Total ms | Request bytes | Response bytes | Semantic compilations | Artifact preparations | Full transfers |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Cold Play | 19973.54 | 1512304 | 3950 | 1 | 1 | 1 |
| Warm Play | 39.01 | 402 | 3728 | 0 | 0 | 0 |
| New pseudo locale | 5813.80 | 421 | 3730 | 0 | 1 | 0 |
| Warm pseudo locale | 39.19 | 426 | 3735 | 0 | 0 | 0 |
| Dirty project name | 7703.86 | 40031 | 3907 | 1 | 1 | 0 |
| Equivalent Save | 160.88 | 437 | 3740 | 0 | 0 | 0 |

The equivalent Save reused the dirty artifact identity. The warm responses
contain a bounded diagnostic preview and count rather than retransmitting
all 3839 artifact findings. Full findings remain in the private artifact's
diagnostics file. Cold and changed preparation still have significant physical
work; the overall artifact key conservatively includes admitted loose sources.

## Lifetime and delivery witnesses

- Native Linux Debug runtime-cache certification and working-validation worker
  certification passed, including dirty source proofs and sparse-file cache
  budget rollover while an artifact remained leased.
- Six focused editor suites passed (89 tests), including overlapping loads,
  crash recovery and capability revocation.
- Fresh Web Debug preview build and opt-in Chromium WASM witness passed. The
  witness uses a same-origin test parent, actual preview server, native worker
  and two independent iframes. It verifies staged gameplay and resource bytes,
  saved/dirty loads and continued operation after releasing an older handle.
  This is not a full cross-origin Electron UI or platform matrix witness.

The physical cache budget currently rolls over the entire disposable cache
after a cold preparation at 1 GiB or 16384 files. It does not evict leased
artifact storage. Worker crashes are reclaimed by the supervising main process;
orphan cleanup after a whole-editor crash is not established by this witness.
Broader comparative performance certification belongs to #832.
