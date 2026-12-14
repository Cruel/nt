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
`500-50m-long` for large workloads. Capture JSONL stdout and native profiling
stderr separately. Use a bounded run and record failures/limits explicitly.
Source hashes, stage/cache work, peak Linux RSS and command-lane latency are
reported by the harness; renderer responsiveness is not measured by this
synchronous-addon witness.
