# Native working-validation generation transport (#828)

This is scoped transport evidence, not the full #832 comparative
certification. The [pre-cutover baseline](WORKING_VALIDATION_TRANSPORT_BASELINE_828.md)
and its original harness remain reproducible at commit `111be1c4b`.

## Feature Lab end-to-end witness

Linux Debug, validation counters enabled, AMD Ryzen 7 5700G (16 logical CPUs),
Node 24.18.0, kernel 6.1.0-35-amd64. Source checkout `216928e60` plus the
native generation cutover changes. CLI SHA-256
`81435c6eb93052b078771d6fa2f66295b2e1c40c36fa6f469d65bb585fbde827`;
addon SHA-256
`6554aa88505c4fb2613e93ad1a5e3d596c28a7fb2517b7c81fe421df2b0a64aa`.
Disposable Feature Lab (310 records), one real addon ProjectSession and the
real persistent CLI worker. The benchmark forwards native generation bytes
without decoding them in JavaScript. Time and RSS are Debug observations, not
release latency budgets.

| Operation | Request bytes incl. framing | Full transfers | Native projection ms | Downstream ms |
|---|---:|---:|---:|---:|
| Cold saved | 1,512,234 | 1 | 119.79 | 18,424.08 |
| Warm saved | 332 | 0 | 6.90 | 148.62 |
| Dirty Dialogue text | 3,717 | 0 | 11.59 | 7,259.60 |
| Warm dirty | 332 | 0 | 7.77 | 137.74 |
| Invalid speaker | 0 | 0 | skipped | skipped |
| Repair | 328 | 0 | 11.55 | 136.97 |
| Save | 391 | 0 | 19.58 | 2,132.25 |

Every admitted pass returned a successful acknowledgment. The invalid
speaker had an attributable Stage 1 missing-reference diagnostic and never
dispatched new downstream work. The generation index retained the previous
compatible generation, so the repair emitted no complete transfer. Save
removed the working overlay without full resynchronization. These timings
were recorded before the subsequent borrowed-YAML-overlay/source-proof
optimization in the same cutover work.

## Larger workloads

The same harness was run with a 180-second process bound for each:

- 500 records / 10,019,232 authored text bytes: native Stage 1 admission
  succeeded and the full initial request was 12,118,396 bytes (3 frames).
- 500 records / 54,504,000 authored text bytes: additional long-passage
  stress variant (`500-50m-long`, 2,000 repetitions in each authored passage)
  admitted and transferred 56,257,368 bytes (4 frames), beyond the previous
  32 MiB logical limit. This is not the original 5,000-record/50 MB baseline.

Neither large cold downstream validation completed within the time bound.
The pipe accepted all request bytes, but an acknowledged large compilation
generation and subsequent single-record edit were **not** certified by these
runs. Do not treat transmission alone as a successful validation result.

### Acknowledged 10 MB workload

A separate `500-10m-sparse-markup` variant retains all five Feature Lab
locales, formatted Dialogue text, named Messages and runtime references.
Each added Dialogue contains a long prose passage with one bold span,
rather than repeating markup tags throughout the passage. This avoids
the pathological number of typography runs in the original stress
fixture. The measured 500 records contain 10,012,322 authored text bytes.
The build was from `bca13c8c9` (CLI SHA-256
`2dff6d039b31f6cad4dac803d83fe29fbb861871baf81f877a26aaba9e11fcdd`,
addon SHA-256
`2f1de4b828e332440ebd660fdc16767669f2161ae44068f2c22a26a72bb48e16`).
The harness uses the same Linux Debug host, real addon and CLI worker.

| Operation | Request bytes | Full transfers | Native projection ms | Downstream ms |
|---|---:|---:|---:|---:|
| Cold saved | 11,765,686 | 1 | 183.31 | 54,538.78 |
| Warm saved | 332 | 0 | 18.46 | 278.92 |
| Dirty Dialogue text | 2,167 | 0 | 32.16 | 39,739.62 |
| Warm dirty | 332 | 0 | 10.26 | 174.39 |
| Invalid speaker | 0 | 0 | skipped | skipped |
| Repair | 328 | 0 | 25.66 | 176.49 |
| Save | 395 | 0 | 19.61 | 9,358.28 |

Every admitted request was acknowledged with no downstream diagnostics.
The changed Dialogue passage was replaced by a short line; the transmitted
replacement reflects the actual smaller record rather than a byte-range
patch. The invalid speaker produced the expected `reference.missing`
diagnostic at its authored YAML location and dispatched no work.
The native generation counters for every capture reported zero complete
Project preparations and zero complete Project bytes serialized. The
dirty capture hashed 48,447 bytes (83 per-fragment/source hashes), versus
10 MB of authored text. The peak RSS was 507,547,648 bytes for the addon
host and 1,026,424,832 bytes for the worker. The dirty command itself took
4,408.76 ms in Debug, so this is a transport success, not an editing
responsiveness pass. Font/localization work accounts for much of the
downstream latency. Raw JSONL and native profiles were retained on the
development host at `/tmp/nt828-sparse10.jsonl` and
`/tmp/nt828-sparse10.profile`.

### Acknowledged 50 MB workload

The `500-50m-sparse-markup` variant deliberately uses only the source locale
to bound independent font work while retaining authored named/structured
Messages, formatting, and runtime dependencies. It is not a replacement
for the original multilingual baseline. The 500 records contain
50,013,402 authored text bytes. The same CLI and addon binaries as the
10 MB run were used. The `delta` mode measures initial admission and a
length-preserving phrase edit in the first long Dialogue passage.

| Operation | Request bytes | Frames | Full transfers | Native projection ms | Downstream ms |
|---|---:|---:|---:|---:|---:|
| Cold saved | 51,761,232 | 4 | 1 | 310.29 | 72,960.03 |
| Dirty Dialogue text | 528,620 | 3 | 0 | 124.79 | 69,096.94 |

Both received successful acknowledgments and zero downstream diagnostics.
The initial request exceeds the old logical 32 MiB ceiling. The ordinary
edit sent approximately 1.02% of the initial request, retaining the long
passage rather than shortening the Project. Its native generation capture
hashed 308,268 bytes (56 hashes) and performed zero complete Project
preparations or serializations. The maximum addon host and worker RSS were
1,416,974,336 and 945,627,136 bytes respectively. Raw results:
`/tmp/nt828-sparse50.jsonl` and `/tmp/nt828-sparse50.profile`.

The transport can therefore admit and update a genuine Project beyond the
old limit; the roughly 69-second Debug downstream pass and 4.67-second
command remain performance concerns rather than synchronization failures.

The 5,000-record baseline limitation remains outstanding. Downstream
compilation and comparative latency/responsiveness qualification remain
separate from the demonstrated incremental transport.

Reproduce (with the current matching addon/CLI built using the standard
`linux-debug` preset):

```sh
NOVELTEA_AUTHORING_PROFILE=1 node editor/scripts/benchmark-native-working-validation-transport.mjs \
  build/linux-debug/tools/editor_tool/native-cli/noveltea \
  build/linux-debug/tools/project_authoring/noveltea-authoring-node.node \
  tests/projects/feature-lab feature-lab
```

Replace the last argument with `500-10m`, `5000-10m`, `5000-50m` or
`500-50m-long` for the original large workloads, or
`500-10m-sparse-markup` for the acknowledged workload above.
Use `500-50m-sparse-markup delta` to reproduce the single-locale 50 MB
initial-admission and phrase-edit witness.
Capture JSONL stdout and native profiling
stderr separately. Use a bounded run and record failures/limits explicitly.
Source hashes, stage/cache work, peak Linux RSS and command-lane latency are
reported by the harness; renderer responsiveness is not measured by this
synchronous-addon witness.

## Behavioral verification

The complete unified validation parity harness passed on Feature Lab and
the spatial reference Project, including automatic/explicit/saved CLI
diagnostic parity, source conflicts, invalid/repair, undo/redo, Save,
shader and font findings, and the Linux syscall proof that working
subprocesses never opened a saved writer lease for writing. The native
worker certification passed with counters enabled, as did
`native_cli_cache_writer_editor_interop`. The spatial fixture now expects
shader modifications to invalidate semantic compilation identity, as
required by #795; unchanged follow-ups still reuse the compiled evidence.
The native generation oracle additionally covers an atomic add/remove
rename and its inverse/forward replay.
